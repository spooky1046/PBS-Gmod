#include "bake_job.h"

#include <windows.h>

#include <chrono>
#include <cstdio>
#include <cstring>

namespace pbs::bake
{
    namespace
    {
        constexpr char kMagic[ 8 ] = { 'P', 'B', 'S', 'B', 'A', 'K', 'E', '1' };

        struct Writer
        {
            std::vector<uint8_t> bytes;
            template <typename T> void Put( const T& v )
            {
                const auto* p = reinterpret_cast<const uint8_t*>( &v );
                bytes.insert( bytes.end(), p, p + sizeof( T ) );
            }
            template <typename T> void PutArray( const std::vector<T>& v )
            {
                Put( uint32_t( v.size() ) );
                const auto* p = reinterpret_cast<const uint8_t*>( v.data() );
                bytes.insert( bytes.end(), p, p + v.size() * sizeof( T ) );
            }
        };

        struct Reader
        {
            const std::vector<uint8_t>& bytes;
            size_t at = 0;
            bool ok = true;
            template <typename T> void Get( T& v )
            {
                if ( at + sizeof( T ) > bytes.size() ) { ok = false; return; }
                std::memcpy( &v, bytes.data() + at, sizeof( T ) );
                at += sizeof( T );
            }
            template <typename T> void GetArray( std::vector<T>& v )
            {
                uint32_t n = 0;
                Get( n );
                if ( !ok || at + size_t( n ) * sizeof( T ) > bytes.size() ) { ok = false; return; }
                v.resize( n );
                std::memcpy( v.data(), bytes.data() + at, size_t( n ) * sizeof( T ) );
                at += size_t( n ) * sizeof( T );
            }
        };

        bool WriteFileAll( const std::wstring& path, const void* data, size_t size )
        {
            const std::wstring temp = path + L".part";
            HANDLE h = CreateFileW( temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( h == INVALID_HANDLE_VALUE ) return false;
            DWORD written = 0;
            const bool ok = WriteFile( h, data, DWORD( size ), &written, nullptr ) && written == size;
            CloseHandle( h );
            if ( !ok ) { DeleteFileW( temp.c_str() ); return false; }
            return MoveFileExW( temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING ) != 0;
        }

        bool ReadFileAll( const std::wstring& path, std::vector<uint8_t>& out )
        {
            HANDLE h = CreateFileW( path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
            if ( h == INVALID_HANDLE_VALUE ) return false;
            LARGE_INTEGER size{};
            GetFileSizeEx( h, &size );
            out.resize( size_t( size.QuadPart ) );
            DWORD read = 0;
            const bool ok = out.empty() || ( ReadFile( h, out.data(), DWORD( out.size() ), &read, nullptr ) && read == out.size() );
            CloseHandle( h );
            return ok;
        }
    }

    bool WriteJob( const std::wstring& path, const Job& job, std::string& error )
    {
        Writer w;
        for ( char c : kMagic ) w.Put( c );
        w.Put( job.spacing );
        w.Put( job.height );
        w.Put( job.visRange );
        w.Put( job.pathRange );
        w.Put( job.maxProbes );
        w.Put( job.threads );
        w.Put( job.boxLo );
        w.Put( job.boxHi );
        char kind[ 16 ] = {};
        strncpy_s( kind, job.key.kind.c_str(), _TRUNCATE );
        w.Put( kind );
        w.Put( job.key.mapChecksum );
        w.Put( job.key.settingsVersion );
        w.Put( job.key.steamAudioVersion );
        w.PutArray( job.vertices );
        w.PutArray( job.triangles );
        w.PutArray( job.materialIndices );
        w.PutArray( job.materials );
        if ( !WriteFileAll( path, w.bytes.data(), w.bytes.size() ) )
        {
            error = "couldn't write the bake job";
            return false;
        }
        return true;
    }

    bool ReadJob( const std::wstring& path, Job& job, std::string& error )
    {
        std::vector<uint8_t> bytes;
        if ( !ReadFileAll( path, bytes ) )
        {
            error = "couldn't read the bake job";
            return false;
        }
        Reader r{ bytes };
        char magic[ 8 ] = {};
        for ( char& c : magic ) r.Get( c );
        if ( !r.ok || std::memcmp( magic, kMagic, 8 ) != 0 )
        {
            error = "not a bake job";
            return false;
        }
        r.Get( job.spacing );
        r.Get( job.height );
        r.Get( job.visRange );
        r.Get( job.pathRange );
        r.Get( job.maxProbes );
        r.Get( job.threads );
        r.Get( job.boxLo );
        r.Get( job.boxHi );
        char kind[ 16 ] = {};
        r.Get( kind );
        job.key.kind.assign( kind, strnlen( kind, sizeof( kind ) ) );
        r.Get( job.key.mapChecksum );
        r.Get( job.key.settingsVersion );
        r.Get( job.key.steamAudioVersion );
        r.GetArray( job.vertices );
        r.GetArray( job.triangles );
        r.GetArray( job.materialIndices );
        r.GetArray( job.materials );
        if ( !r.ok || job.materialIndices.size() != job.triangles.size() )
        {
            error = "the bake job is damaged";
            return false;
        }
        return true;
    }

    bool WriteStatus( const std::wstring& path, const Status& s )
    {
        char line[ 512 ];
        const int n = std::snprintf( line, sizeof( line ), "%s %.4f %d %.2f %s", s.phase.c_str(), s.progress, s.probes, s.spacing, s.message.c_str() );
        return n > 0 && WriteFileAll( path, line, size_t( std::min( n, int( sizeof( line ) - 1 ) ) ) );
    }

    bool ReadStatus( const std::wstring& path, Status& s )
    {
        std::vector<uint8_t> bytes;
        if ( !ReadFileAll( path, bytes ) || bytes.empty() ) return false;
        const std::string text( bytes.begin(), bytes.end() );
        char phase[ 32 ] = {};
        int consumed = 0;
        if ( std::sscanf( text.c_str(), "%31s %f %d %f %n", phase, &s.progress, &s.probes, &s.spacing, &consumed ) < 4 ) return false;
        s.phase = phase;
        s.message = consumed > 0 && size_t( consumed ) <= text.size() ? text.substr( size_t( consumed ) ) : "";
        return true;
    }

    namespace
    {
        struct ProgressData
        {
            void ( *report )( const Status&, void* );
            void* user;
            Status status;
            std::chrono::steady_clock::time_point last;
        };

        void IPLCALL OnProgress( IPLfloat32 progress, void* userData )
        {
            auto* d = static_cast<ProgressData*>( userData );
            const auto now = std::chrono::steady_clock::now();
            if ( now - d->last < std::chrono::milliseconds( 150 ) && progress < 1.0f ) return;
            d->last = now;
            d->status.progress = progress;
            if ( d->report ) d->report( d->status, d->user );
        }
    }

    bool Run( const Job& job, const std::wstring& outPath, void ( *report )( const Status&, void* ), void* user, std::string& error )
    {
        ProgressData pd{ report, user, {}, {} };
        auto say = [ & ]( const char* phase )
        {
            pd.status.phase = phase;
            if ( report ) report( pd.status, user );
        };
        say( "starting" );

        IPLContext context = nullptr;
        IPLContextSettings cs{};
        cs.version = STEAMAUDIO_VERSION;
        if ( iplContextCreate( &cs, &context ) != IPL_STATUS_SUCCESS )
        {
            error = "iplContextCreate failed";
            return false;
        }
        IPLEmbreeDevice embree = nullptr;
        IPLSceneSettings ss{};
        ss.type = IPL_SCENETYPE_DEFAULT;
        if ( iplEmbreeDeviceCreate( context, nullptr, &embree ) == IPL_STATUS_SUCCESS )
        {
            ss.type = IPL_SCENETYPE_EMBREE;
            ss.embreeDevice = embree;
        }
        IPLScene scene = nullptr;
        IPLStaticMesh mesh = nullptr;
        IPLProbeArray array = nullptr;
        IPLProbeBatch batch = nullptr;
        bool ok = false;
        do
        {
            if ( iplSceneCreate( context, &ss, &scene ) != IPL_STATUS_SUCCESS ) { error = "iplSceneCreate failed"; break; }
            IPLStaticMeshSettings ms{};
            ms.numVertices = int( job.vertices.size() );
            ms.numTriangles = int( job.triangles.size() );
            ms.numMaterials = int( job.materials.size() );
            ms.vertices = const_cast<IPLVector3*>( job.vertices.data() );
            ms.triangles = const_cast<IPLTriangle*>( job.triangles.data() );
            ms.materialIndices = const_cast<IPLint32*>( job.materialIndices.data() );
            ms.materials = const_cast<IPLMaterial*>( job.materials.data() );
            if ( job.triangles.empty() || iplStaticMeshCreate( scene, &ms, &mesh ) != IPL_STATUS_SUCCESS ) { error = "no geometry"; break; }
            iplStaticMeshAdd( mesh, scene );
            iplSceneCommit( scene );

            // Probes at head height over every floor in the tile. Steam Audio's probe volume is
            // a unit cube centred on the origin (not 0..1 as phonon.h says; pathing test).
            say( "probes" );
            IPLProbeGenerationParams gen{};
            gen.type = IPL_PROBEGENERATIONTYPE_UNIFORMFLOOR;
            gen.spacing = job.spacing;
            gen.height = job.height;
            gen.transform.elements[ 0 ][ 0 ] = job.boxHi.x - job.boxLo.x;
            gen.transform.elements[ 1 ][ 1 ] = job.boxHi.y - job.boxLo.y;
            gen.transform.elements[ 2 ][ 2 ] = job.boxHi.z - job.boxLo.z;
            gen.transform.elements[ 0 ][ 3 ] = 0.5f * ( job.boxLo.x + job.boxHi.x );
            gen.transform.elements[ 1 ][ 3 ] = 0.5f * ( job.boxLo.y + job.boxHi.y );
            gen.transform.elements[ 2 ][ 3 ] = 0.5f * ( job.boxLo.z + job.boxHi.z );
            gen.transform.elements[ 3 ][ 3 ] = 1.0f;
            int probes = 0;
            for ( int attempt = 0; attempt < 4; attempt++ )
            {
                if ( array ) iplProbeArrayRelease( &array );
                if ( iplProbeArrayCreate( context, &array ) != IPL_STATUS_SUCCESS ) { array = nullptr; break; }
                iplProbeArrayGenerateProbes( array, scene, &gen );
                probes = iplProbeArrayGetNumProbes( array );
                if ( probes <= job.maxProbes ) break;
                gen.spacing *= 1.5f;   // a crowded tile gets a wider spacing, never an oversized bake
            }
            pd.status.probes = probes;
            pd.status.spacing = gen.spacing;
            if ( !array ) { error = "couldn't create probes"; break; }
            if ( probes == 0 ) { error = "no floors found for probes"; break; }
            if ( probes > job.maxProbes ) { error = "too many probes (" + std::to_string( probes ) + ")"; break; }
            if ( iplProbeBatchCreate( context, &batch ) != IPL_STATUS_SUCCESS ) { error = "iplProbeBatchCreate failed"; break; }
            iplProbeBatchAddProbeArray( batch, array );
            iplProbeBatchCommit( batch );

            say( "baking" );
            IPLPathBakeParams bp{};
            bp.scene = scene;
            bp.probeBatch = batch;
            bp.identifier.type = IPL_BAKEDDATATYPE_PATHING;
            bp.identifier.variation = IPL_BAKEDDATAVARIATION_DYNAMIC;
            bp.numSamples = 1;
            bp.radius = 0.5f;
            bp.threshold = 0.5f;
            bp.visRange = job.visRange;
            bp.pathRange = job.pathRange;
            bp.numThreads = std::max( 1, int( job.threads ) );
            iplPathBakerBake( context, &bp, OnProgress, &pd );

            say( "saving" );
            IPLSerializedObjectSettings so{ nullptr, 0 };
            IPLSerializedObject object = nullptr;
            if ( iplSerializedObjectCreate( context, &so, &object ) != IPL_STATUS_SUCCESS ) { error = "iplSerializedObjectCreate failed"; break; }
            iplProbeBatchSave( batch, object );
            const IPLbyte* data = iplSerializedObjectGetData( object );
            const std::vector<uint8_t> payload( data, data + size_t( iplSerializedObjectGetSize( object ) ) );
            iplSerializedObjectRelease( &object );
            ok = cache::Write( outPath, job.key, payload, error );
        } while ( false );

        if ( batch ) iplProbeBatchRelease( &batch );
        if ( array ) iplProbeArrayRelease( &array );
        if ( mesh && scene ) iplStaticMeshRemove( mesh, scene );
        if ( mesh ) iplStaticMeshRelease( &mesh );
        if ( scene ) iplSceneRelease( &scene );
        if ( embree ) iplEmbreeDeviceRelease( &embree );
        iplContextRelease( &context );
        return ok;
    }
}
