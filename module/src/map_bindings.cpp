#include "map_bindings.h"

#include "acoustics/occlusion.h"
#include "engine/coords.h"
#include "engine/engine.h"
#include "geometry/bsp.h"
#include "geometry/world.h"
#include "loader.h"
#include "cache/cache_file.h"
#include "soundmap_bindings.h"

#include <windows.h>
#include <phonon.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

using namespace GarrysMod::Lua;

namespace pbs
{
    namespace
    {
        enum class MapPhase : int { Idle, Parsed, Building, Built, Failed, Cancelled, Active };
        const char* const kPhaseNames[] = { "idle", "parsed", "building", "built", "failed", "cancelled", "active" };

        struct MapState
        {
            Engine* engine = nullptr;
            int version = 0;
            std::string name;
            std::array<geo::LumpData, geo::kNumLumps> lumps;
            std::unique_ptr<geo::Bsp> bsp;
            uint64_t mapHash = 0;   // the map file's version: its lumps PBS reads, hashed when parsed
            cache::HashChain lumpHash;   // ... as the lumps arrive (in order: MapParse takes it)
            std::unordered_map<std::string, geo::PropModel> props;
            std::shared_ptr<geo::World> world;
            std::vector<AcousticMaterial> materials;

            std::thread thread;
            std::atomic<bool> cancel{ false };
            std::atomic<float> progress{ 0.0f };
            std::atomic<int> phase{ int( MapPhase::Idle ) };
            std::mutex mutex;   // error
            std::string error;
        };

        MapState g_map;

        void JoinBuild()
        {
            g_map.cancel = true;
            if ( g_map.thread.joinable() ) g_map.thread.join();
            g_map.cancel = false;
        }

        Occlusion* Occ() { return g_map.engine ? g_map.engine->GetOcclusion() : nullptr; }
        Reflections* Refl() { return g_map.engine ? g_map.engine->GetReflections() : nullptr; }

        void SetError( const std::string& e )
        {
            std::lock_guard<std::mutex> lock( g_map.mutex );
            g_map.error = e;
        }

        int AbsIndex( ILuaBase* LUA, int index )
        {
            return index < 0 ? LUA->Top() + index + 1 : index;
        }

        float TableNumber( ILuaBase* LUA, int table, const char* key, float fallback )
        {
            LUA->GetField( table, key );
            const float v = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : fallback;
            LUA->Pop();
            return v;
        }

        bool TableBool( ILuaBase* LUA, int table, const char* key, bool fallback )
        {
            LUA->GetField( table, key );
            const bool v = LUA->IsType( -1, Type::Bool ) ? LUA->GetBool( -1 ) : fallback;
            LUA->Pop();
            return v;
        }

        void TableBands( ILuaBase* LUA, int table, const char* key, float out[ 3 ] )
        {
            LUA->GetField( table, key );
            if ( LUA->IsType( -1, Type::Table ) )
            {
                const int t = AbsIndex( LUA, -1 );
                for ( int b = 0; b < 3; b++ )
                {
                    LUA->PushNumber( b + 1 );
                    LUA->GetTable( t );
                    if ( LUA->IsType( -1, Type::Number ) ) out[ b ] = float( LUA->GetNumber( -1 ) );
                    LUA->Pop();
                }
            }
            LUA->Pop();
        }

        // { { x, y, z, x, y, z, ... }, ... }: one triangle soup per hull.
        std::vector<std::vector<Vec3>> ReadHulls( ILuaBase* LUA, int index )
        {
            std::vector<std::vector<Vec3>> hulls;
            const int t = AbsIndex( LUA, index );
            const int n = int( LUA->ObjLen( t ) );
            for ( int i = 1; i <= n; i++ )
            {
                LUA->PushNumber( i );
                LUA->GetTable( t );
                if ( LUA->IsType( -1, Type::Table ) )
                {
                    const int h = AbsIndex( LUA, -1 );
                    const int count = int( LUA->ObjLen( h ) );
                    std::vector<Vec3> soup;
                    soup.reserve( size_t( count / 3 ) );
                    for ( int k = 1; k + 2 <= count; k += 3 )
                    {
                        float c[ 3 ];
                        for ( int j = 0; j < 3; j++ )
                        {
                            LUA->PushNumber( k + j );
                            LUA->GetTable( h );
                            c[ j ] = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : 0.0f;
                            LUA->Pop();
                        }
                        soup.push_back( { c[ 0 ], c[ 1 ], c[ 2 ] } );
                    }
                    if ( soup.size() >= 12 ) hulls.push_back( std::move( soup ) );
                }
                LUA->Pop();
            }
            return hulls;
        }

        Vec3 ArgVec( ILuaBase* LUA, int first )
        {
            return { float( LUA->CheckNumber( first ) ), float( LUA->CheckNumber( first + 1 ) ), float( LUA->CheckNumber( first + 2 ) ) };
        }

        geo::Transform ArgTransform( ILuaBase* LUA, int first )
        {
            return geo::Transform::FromAngles( ArgVec( LUA, first ), ArgVec( LUA, first + 3 ) );
        }

        std::string SafeFileName( const char* s )
        {
            std::string out;
            for ( const char* p = s; *p && out.size() < 64; p++ )
            {
                const char c = *p;
                out += ( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '-' ) ? c : '_';
            }
            return out.empty() ? "map" : out;
        }

        std::wstring DataFolderW( const char* sub )
        {
            std::wstring dir = ModuleDirectory() + L"..\\..\\data\\pbs\\";
            CreateDirectoryW( dir.c_str(), nullptr );
            dir += std::wstring( sub, sub + strlen( sub ) ) + L"\\";
            CreateDirectoryW( dir.c_str(), nullptr );
            return dir;
        }

        std::string DataFolder( const char* sub )
        {
            std::wstring dir = ModuleDirectory() + L"..\\..\\data\\pbs\\";
            CreateDirectoryW( dir.c_str(), nullptr );
            dir += std::wstring( sub, sub + strlen( sub ) ) + L"\\";
            CreateDirectoryW( dir.c_str(), nullptr );
            const int len = WideCharToMultiByte( CP_ACP, 0, dir.c_str(), -1, nullptr, 0, nullptr, nullptr );
            std::string out( size_t( std::max( 0, len - 1 ) ), '\0' );
            WideCharToMultiByte( CP_ACP, 0, dir.c_str(), -1, out.data(), len, nullptr, nullptr );
            return out;
        }

        IPLMaterial ToIpl( const AcousticMaterial& m )
        {
            IPLMaterial i{};
            for ( int b = 0; b < 3; b++ )
            {
                i.absorption[ b ] = m.absorption[ b ];
                i.transmission[ b ] = m.transmission[ b ];
            }
            i.scattering = m.scattering;
            return i;
        }
    }

    void SetMapEngine( Engine* engine )
    {
        g_map.engine = engine;
        if ( engine )
        {
            const soundmap::ReadyMap ready = CurrentReadySoundMap();
            engine->SetSoundMap( ready.map, ready.propagator );
        }
    }

    void ShutdownMaps()
    {
        ShutdownSoundMap();
        JoinBuild();
        if ( Occlusion* o = Occ() ) o->ClearWorld();
        if ( Reflections* r = Refl() ) r->ClearWorld();
        g_map.bsp.reset();
        g_map.mapHash = 0;
        g_map.props.clear();
        g_map.world.reset();
        g_map.materials.clear();
        g_map.phase = int( MapPhase::Idle );
    }

    namespace
    {
        constexpr uint64_t kMapHashSeed = 0x5042534D41503031ull;   // "PBSMAP01"
        // Only the lumps PBS needs are in the map's version: the optional ones (areaportals, round 12)
        // are left out, so a map's bakes from before stay its own.
        bool MapHashSkips( int index ) { return std::find( std::begin( geo::kOptionalLumps ), std::end( geo::kOptionalLumps ), index ) != std::end( geo::kOptionalLumps ); }

        // pbs.MapBegin( bspVersion, mapName ): forget the previous map and start receiving lumps.
        LUA_FUNCTION( MapBegin )
        {
            ShutdownMaps();
            g_map.version = int( LUA->CheckNumber( 1 ) );
            g_map.name = LUA->IsType( 2, Type::String ) ? SafeFileName( LUA->GetString( 2 ) ) : "map";
            for ( auto& l : g_map.lumps ) l = geo::LumpData{};
            g_map.lumpHash.Start( kMapHashSeed );
            SetError( "" );
            return 0;
        }

        // pbs.MapLump( index, fileOffset, lumpVersion, fourCC, bytes )
        LUA_FUNCTION( MapLump )
        {
            const int index = int( LUA->CheckNumber( 1 ) );
            if ( index < 0 || index >= geo::kNumLumps ) return 0;
            geo::LumpData& l = g_map.lumps[ size_t( index ) ];
            l.fileOffset = int( LUA->CheckNumber( 2 ) );
            l.version = int( LUA->CheckNumber( 3 ) );
            l.uncompressedSize = int( LUA->CheckNumber( 4 ) );
            unsigned int len = 0;
            const char* bytes = LUA->GetString( 5, &len );
            if ( bytes && len ) l.bytes.assign( reinterpret_cast<const uint8_t*>( bytes ), reinterpret_cast<const uint8_t*>( bytes ) + len );
            else l.bytes.clear();
            if ( !MapHashSkips( index ) ) g_map.lumpHash.Add( index, l.bytes.data(), l.bytes.size() );
            return 0;
        }

        // pbs.MapParse() -> ok, error | info { counts..., propModels = { [name] = solid } }
        LUA_FUNCTION( MapParse )
        {
            auto bsp = std::make_unique<geo::Bsp>();
            std::string error;
            if ( !geo::ParseBsp( g_map.version, g_map.lumps, *bsp, error ) )
            {
                g_map.phase = int( MapPhase::Failed );
                SetError( error );
                LUA->PushBool( false );
                LUA->PushString( error.c_str() );
                return 2;
            }
            // The map file's version (for saved sound maps), before the raw bytes go: hashed as the
            // lumps came (cl_map.lua sends them in order), else here.
            g_map.mapHash = g_map.lumpHash.value;
            if ( !g_map.lumpHash.ordered )
            {
                cache::HashChain all;
                all.Start( kMapHashSeed );
                for ( size_t i = 0; i < g_map.lumps.size(); i++ )
                    if ( !MapHashSkips( int( i ) ) ) all.Add( int( i ), g_map.lumps[ i ].bytes.data(), g_map.lumps[ i ].bytes.size() );
                g_map.mapHash = all.value;
            }
            g_map.lumpHash.ordered = false;
            for ( auto& l : g_map.lumps ) l = geo::LumpData{};   // parsed: the raw bytes aren't needed
            g_map.bsp = std::move( bsp );
            g_map.props.clear();
            g_map.phase = int( MapPhase::Parsed );

            const geo::Bsp& b = *g_map.bsp;
            LUA->PushBool( true );
            LUA->CreateTable();
            LUA->PushNumber( double( b.brushes.size() ) );     LUA->SetField( -2, "brushes" );
            LUA->PushNumber( double( b.models.size() ) );      LUA->SetField( -2, "models" );
            LUA->PushNumber( double( b.dispInfos.size() ) );   LUA->SetField( -2, "displacements" );
            LUA->PushNumber( double( b.props.size() ) );       LUA->SetField( -2, "props" );
            LUA->PushNumber( b.staticPropVersion );            LUA->SetField( -2, "propVersion" );
            LUA->PushNumber( double( b.brushEntities.size() ) ); LUA->SetField( -2, "brushEntities" );
            LUA->CreateTable();
            for ( size_t i = 0; i < b.warnings.size(); i++ )
            {
                LUA->PushNumber( double( i + 1 ) );
                LUA->PushString( b.warnings[ i ].c_str() );
                LUA->SetTable( -3 );
            }
            LUA->SetField( -2, "warnings" );
            // Models that at least one solid prop uses, with the strongest solidity seen.
            std::unordered_map<int, int> solidity;
            for ( const geo::StaticProp& p : b.props )
                if ( p.solid != 0 ) solidity[ p.model ] = std::max( solidity[ p.model ], p.solid );
            LUA->CreateTable();
            for ( const auto& [ model, solid ] : solidity )
            {
                LUA->PushNumber( solid );
                LUA->SetField( -2, b.propModels[ size_t( model ) ].c_str() );
            }
            LUA->SetField( -2, "propModels" );
            return 2;
        }

        // pbs.MapPropModel( name, surfaceprop, hulls )
        LUA_FUNCTION( MapPropModel )
        {
            const char* name = LUA->CheckString( 1 );
            const char* surface = LUA->CheckString( 2 );
            LUA->CheckType( 3, Type::Table );
            geo::PropModel m;
            m.surface = surface;
            m.hulls = ReadHulls( LUA, 3 );
            g_map.props[ name ] = std::move( m );
            return 0;
        }

        // pbs.MapBuild() -> ok: builds the world on a worker thread.
        LUA_FUNCTION( MapBuild )
        {
            if ( g_map.phase != int( MapPhase::Parsed ) || !g_map.bsp )
            {
                LUA->PushBool( false );
                return 1;
            }
            JoinBuild();
            g_map.progress = 0.0f;
            g_map.phase = int( MapPhase::Building );
            g_map.thread = std::thread( []()
            {
                auto world = std::make_shared<geo::World>();
                geo::BuildInput in;
                in.bsp = g_map.bsp.get();
                in.propModels = g_map.props;
                in.cancel = &g_map.cancel;
                in.progress = []( float f ) { g_map.progress = f; };
                std::string error;
                if ( geo::BuildWorld( in, *world, error ) )
                {
                    g_map.world = world;
                    g_map.phase = int( MapPhase::Built );
                }
                else
                {
                    SetError( error );
                    g_map.phase = int( g_map.cancel ? MapPhase::Cancelled : MapPhase::Failed );
                }
            } );
            LUA->PushBool( true );
            return 1;
        }

        // pbs.MapStatus() -> phase, progress, error
        LUA_FUNCTION( MapStatus )
        {
            LUA->PushString( kPhaseNames[ g_map.phase.load() ] );
            LUA->PushNumber( g_map.progress.load() );
            std::lock_guard<std::mutex> lock( g_map.mutex );
            LUA->PushString( g_map.error.c_str() );
            return 3;
        }

        // pbs.MapCancel()
        LUA_FUNCTION( MapCancel )
        {
            (void)LUA;
            if ( g_map.phase == int( MapPhase::Building ) ) JoinBuild();
            if ( Reflections* r = Refl() ) r->CancelBake();
            return 0;
        }

        // pbs.MapClear(): forget the map; sounds play unoccluded.
        LUA_FUNCTION( MapClear )
        {
            (void)LUA;
            ShutdownMaps();
            return 0;
        }

        // pbs.MapStats() -> table
        LUA_FUNCTION( MapStats )
        {
            LUA->CreateTable();
            if ( !g_map.world || g_map.phase < int( MapPhase::Built ) || g_map.phase == int( MapPhase::Failed ) || g_map.phase == int( MapPhase::Cancelled ) ) return 1;
            const geo::BuildStats& s = g_map.world->stats;
            LUA->PushNumber( s.brushesBlock );     LUA->SetField( -2, "brushesBlock" );
            LUA->PushNumber( s.brushesGrate );     LUA->SetField( -2, "brushesGrate" );
            LUA->PushNumber( s.brushesWater );     LUA->SetField( -2, "brushesWater" );
            LUA->PushNumber( s.brushesSkipped );   LUA->SetField( -2, "brushesSkipped" );
            LUA->PushNumber( s.displacements );    LUA->SetField( -2, "displacements" );
            LUA->PushNumber( s.staticEntities );   LUA->SetField( -2, "staticEntities" );
            LUA->PushNumber( s.dynamicModels );    LUA->SetField( -2, "dynamicModels" );
            LUA->PushNumber( s.propsPlaced );      LUA->SetField( -2, "propsPlaced" );
            LUA->PushNumber( s.propsSkipped );     LUA->SetField( -2, "propsSkipped" );
            LUA->PushNumber( s.propsMissing );     LUA->SetField( -2, "propsMissing" );
            LUA->PushNumber( s.triangles );        LUA->SetField( -2, "triangles" );
            LUA->PushNumber( double( g_map.world->solids.size() ) ); LUA->SetField( -2, "solids" );
            LUA->PushNumber( double( g_map.world->surfaces.size() ) ); LUA->SetField( -2, "surfaces" );
            Vec3 lo, hi;
            g_map.world->mesh.Bounds( lo, hi );
            for ( const auto& [ key, v ] : { std::pair<const char*, Vec3>{ "mins", lo }, std::pair<const char*, Vec3>{ "maxs", hi } } )
            {
                LUA->CreateTable();
                LUA->PushNumber( v.x ); LUA->SetField( -2, "x" );
                LUA->PushNumber( v.y ); LUA->SetField( -2, "y" );
                LUA->PushNumber( v.z ); LUA->SetField( -2, "z" );
                LUA->SetField( -2, key );
            }
            LUA->CreateTable();
            for ( size_t i = 0; i < g_map.world->dynamicModelIndices.size(); i++ )
            {
                LUA->PushNumber( double( i + 1 ) );
                LUA->PushNumber( g_map.world->dynamicModelIndices[ i ] );
                LUA->SetTable( -3 );
            }
            LUA->SetField( -2, "dynamic" );
            return 1;
        }

        // pbs.MapSurfaces() -> { name, ... } (once built)
        LUA_FUNCTION( MapSurfaces )
        {
            LUA->CreateTable();
            if ( !g_map.world || ( g_map.phase != int( MapPhase::Built ) && g_map.phase != int( MapPhase::Active ) ) ) return 1;
            for ( size_t i = 0; i < g_map.world->surfaces.size(); i++ )
            {
                LUA->PushNumber( double( i + 1 ) );
                LUA->PushString( g_map.world->surfaces[ i ].c_str() );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        // pbs.MapActivate( materials, surfaceMaterials ) -> ok
        //   materials: { { name, absorption = {3}, scattering, transmission = {3}, reference, open,
        //     quiet = {3}, most, density, skin }, ... } (AcousticMaterial, occlusion.h)
        //   surfaceMaterials: material index (1-based) per surface, in MapSurfaces order
        LUA_FUNCTION( MapActivate )
        {
            LUA->CheckType( 1, Type::Table );
            LUA->CheckType( 2, Type::Table );
            if ( !g_map.world || ( g_map.phase != int( MapPhase::Built ) && g_map.phase != int( MapPhase::Active ) ) || !Occ() )
            {
                LUA->PushBool( false );
                return 1;
            }
            if ( g_map.thread.joinable() ) g_map.thread.join();

            std::vector<AcousticMaterial> materials;
            const int n = int( LUA->ObjLen( 1 ) );
            for ( int i = 1; i <= n; i++ )
            {
                LUA->PushNumber( i );
                LUA->GetTable( 1 );
                AcousticMaterial m;
                if ( LUA->IsType( -1, Type::Table ) )
                {
                    const int t = AbsIndex( LUA, -1 );
                    LUA->GetField( t, "name" );
                    if ( LUA->IsType( -1, Type::String ) ) m.name = LUA->GetString( -1 );
                    LUA->Pop();
                    TableBands( LUA, t, "absorption", m.absorption );
                    TableBands( LUA, t, "transmission", m.transmission );
                    m.scattering = TableNumber( LUA, t, "scattering", m.scattering );
                    m.referenceMetres = TableNumber( LUA, t, "reference", m.referenceMetres );
                    m.open = TableBool( LUA, t, "open", false );
                    TableBands( LUA, t, "quiet", m.quiet );
                    m.most = TableNumber( LUA, t, "most", m.most );
                    m.density = TableNumber( LUA, t, "density", m.density );
                    m.skin = TableBool( LUA, t, "skin", false );
                }
                LUA->Pop();
                materials.push_back( m );
            }

            geo::World& w = *g_map.world;
            w.surfaceMaterial.assign( w.surfaces.size(), 0 );
            const int count = int( LUA->ObjLen( 2 ) );
            for ( int i = 1; i <= count && i <= int( w.surfaces.size() ); i++ )
            {
                LUA->PushNumber( i );
                LUA->GetTable( 2 );
                if ( LUA->IsType( -1, Type::Number ) )
                {
                    const int m = int( LUA->GetNumber( -1 ) ) - 1;
                    w.surfaceMaterial[ size_t( i - 1 ) ] = ( m >= 0 && m < int( materials.size() ) ) ? m : 0;
                }
                LUA->Pop();
            }
            g_map.materials = materials;
            if ( Reflections* r = Refl() )
            {
                const std::string file = g_map.name + "_pathing";   // + _<tile x>_<tile y>.dat
                r->SetCache( DataFolderW( "cache" ) + std::wstring( file.begin(), file.end() ), 0 );
                r->SetWorld( g_map.world, materials );
            }
            Occ()->SetWorld( g_map.world, std::move( materials ) );
            g_map.phase = int( MapPhase::Active );
            LUA->PushBool( true );
            return 1;
        }

        // pbs.MapSaveOBJ( name ) -> path, { vertices, mins, maxs } | nil, error: the Steam Audio
        // scene as an OBJ in data/pbs/obj (A10.1).
        LUA_FUNCTION( MapSaveOBJ )
        {
            const char* name = LUA->CheckString( 1 );
            if ( !g_map.world || g_map.phase != int( MapPhase::Active ) || !g_map.engine || !g_map.engine->Context() )
            {
                LUA->PushNil();
                LUA->PushString( "no active map" );
                return 2;
            }
            const geo::World& w = *g_map.world;
            IPLSceneSettings sceneSettings{};
            sceneSettings.type = IPL_SCENETYPE_DEFAULT;
            IPLScene scene = nullptr;
            if ( iplSceneCreate( g_map.engine->Context(), &sceneSettings, &scene ) != IPL_STATUS_SUCCESS )
            {
                LUA->PushNil();
                LUA->PushString( "iplSceneCreate failed" );
                return 2;
            }
            std::vector<IPLVector3> vertices( w.mesh.vertices.size() );
            for ( size_t i = 0; i < vertices.size(); i++ ) vertices[ i ] = ToSteamAudioPoint( w.mesh.vertices[ i ] );
            std::vector<IPLTriangle> triangles( w.mesh.triangles.size() );
            std::vector<IPLint32> materialIndices( w.mesh.triangles.size() );
            for ( size_t i = 0; i < triangles.size(); i++ )
            {
                for ( int k = 0; k < 3; k++ ) triangles[ i ].indices[ k ] = w.mesh.triangles[ i ][ size_t( k ) ];
                const int s = w.mesh.surfaces[ i ];
                materialIndices[ i ] = ( s >= 0 && s < int( w.surfaceMaterial.size() ) ) ? w.surfaceMaterial[ size_t( s ) ] : 0;
            }
            std::vector<IPLMaterial> materials;
            for ( const AcousticMaterial& m : g_map.materials ) materials.push_back( ToIpl( m ) );
            if ( materials.empty() ) materials.push_back( ToIpl( AcousticMaterial{} ) );

            IPLStaticMeshSettings meshSettings{};
            meshSettings.numVertices = int( vertices.size() );
            meshSettings.numTriangles = int( triangles.size() );
            meshSettings.numMaterials = int( materials.size() );
            meshSettings.vertices = vertices.data();
            meshSettings.triangles = triangles.data();
            meshSettings.materialIndices = materialIndices.data();
            meshSettings.materials = materials.data();
            IPLStaticMesh mesh = nullptr;
            if ( iplStaticMeshCreate( scene, &meshSettings, &mesh ) != IPL_STATUS_SUCCESS )
            {
                iplSceneRelease( &scene );
                LUA->PushNil();
                LUA->PushString( "iplStaticMeshCreate failed" );
                return 2;
            }
            iplStaticMeshAdd( mesh, scene );
            iplSceneCommit( scene );
            const std::string path = DataFolder( "obj" ) + SafeFileName( name ) + ".obj";   // used as given
            iplSceneSaveOBJ( scene, path.c_str() );
            iplStaticMeshRemove( mesh, scene );
            iplStaticMeshRelease( &mesh );
            iplSceneRelease( &scene );

            // Read the file back: vertex count and bounds, converted back to Source units, so
            // the test checks what was actually written (A10.1 scale test).
            std::string written;
            FILE* f = nullptr;
            for ( const std::string& candidate : { path } )
            {
                f = std::fopen( candidate.c_str(), "r" );
                if ( f ) { written = candidate; break; }
            }
            if ( !f )
            {
                LUA->PushNil();
                LUA->PushString( "the OBJ file wasn't written" );
                return 2;
            }
            int objVertices = 0;
            Vec3 lo{ 1e30f, 1e30f, 1e30f }, hi{ -1e30f, -1e30f, -1e30f };
            char line[ 256 ];
            while ( std::fgets( line, sizeof( line ), f ) )
            {
                float x, y, z;
                if ( line[ 0 ] == 'v' && line[ 1 ] == ' ' && std::sscanf( line + 2, "%f %f %f", &x, &y, &z ) == 3 )
                {
                    // Steam Audio (x, y, z) = 0.0254 * (-sy, sz, -sx)
                    const Vec3 src{ -z / kMetresPerUnit, -x / kMetresPerUnit, y / kMetresPerUnit };
                    lo = { std::min( lo.x, src.x ), std::min( lo.y, src.y ), std::min( lo.z, src.z ) };
                    hi = { std::max( hi.x, src.x ), std::max( hi.y, src.y ), std::max( hi.z, src.z ) };
                    objVertices++;
                }
            }
            std::fclose( f );
            LUA->PushString( written.c_str() );
            LUA->CreateTable();
            LUA->PushNumber( objVertices ); LUA->SetField( -2, "vertices" );
            for ( const auto& [ key, v ] : { std::pair<const char*, Vec3>{ "mins", lo }, std::pair<const char*, Vec3>{ "maxs", hi } } )
            {
                LUA->CreateTable();
                LUA->PushNumber( v.x ); LUA->SetField( -2, "x" );
                LUA->PushNumber( v.y ); LUA->SetField( -2, "y" );
                LUA->PushNumber( v.z ); LUA->SetField( -2, "z" );
                LUA->SetField( -2, key );
            }
            return 2;
        }

        // pbs.MapTrace( ax, ay, az, bx, by, bz ) -> fraction of the first blocking hit (1 = clear)
        LUA_FUNCTION( MapTrace )
        {
            if ( !g_map.world || g_map.phase != int( MapPhase::Active ) )
            {
                LUA->PushNumber( 1.0 );
                return 1;
            }
            LUA->PushNumber( g_map.world->FirstHit( ArgVec( LUA, 1 ), ArgVec( LUA, 4 ) ) );
            return 1;
        }

        // pbs.MapTraceInfo( ax, ay, az, bx, by, bz ) -> fraction, { brush, contents, surface, mins, maxs } | nil
        LUA_FUNCTION( MapTraceInfo )
        {
            if ( !g_map.world || g_map.phase != int( MapPhase::Active ) )
            {
                LUA->PushNumber( 1.0 );
                return 1;
            }
            int solid = -1;
            LUA->PushNumber( g_map.world->FirstHit( ArgVec( LUA, 1 ), ArgVec( LUA, 4 ), &solid ) );
            if ( solid < 0 ) return 1;
            const geo::ConvexSolid& s = g_map.world->solids[ size_t( solid ) ];
            LUA->CreateTable();
            LUA->PushNumber( s.brush );     LUA->SetField( -2, "brush" );
            LUA->PushNumber( double( s.contents ) ); LUA->SetField( -2, "contents" );
            LUA->PushString( s.surface >= 0 && s.surface < int( g_map.world->surfaces.size() ) ? g_map.world->surfaces[ size_t( s.surface ) ].c_str() : "" );
            LUA->SetField( -2, "surface" );
            char buf[ 128 ];
            std::snprintf( buf, sizeof( buf ), "%.0f %.0f %.0f", s.mins.x, s.mins.y, s.mins.z );
            LUA->PushString( buf ); LUA->SetField( -2, "mins" );
            std::snprintf( buf, sizeof( buf ), "%.0f %.0f %.0f", s.maxs.x, s.maxs.y, s.maxs.z );
            LUA->PushString( buf ); LUA->SetField( -2, "maxs" );
            return 2;
        }

        // pbs.MapInside( x, y, z ) -> inside a blocking solid
        LUA_FUNCTION( MapInside )
        {
            LUA->PushBool( g_map.world && g_map.phase == int( MapPhase::Active ) && g_map.world->InsideBlockingSolid( ArgVec( LUA, 1 ) ) );
            return 1;
        }

        // pbs.MapCrossings( ax, ay, az, bx, by, bz ) -> { { material = n (1-based), metres = m }, ... }
        LUA_FUNCTION( MapCrossings )
        {
            LUA->CreateTable();
            if ( !Occ() ) return 1;
            const auto list = Occ()->Crossings( ArgVec( LUA, 1 ), ArgVec( LUA, 4 ) );
            for ( size_t i = 0; i < list.size(); i++ )
            {
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                LUA->PushNumber( list[ i ].material + 1 ); LUA->SetField( -2, "material" );
                LUA->PushNumber( list[ i ].metres );       LUA->SetField( -2, "metres" );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        void PushPath( ILuaBase* LUA, const DirectPath& p )
        {
            LUA->PushNumber( p.occlusion );
            for ( int k = 0; k < 3; k++ ) LUA->PushNumber( p.transmission[ k ] );
        }

        // pbs.OcclusionCompute( lx, ly, lz, sx, sy, sz [, level = 75] ) -> occlusion, tLow, tMid, tHigh
        LUA_FUNCTION( OcclusionCompute )
        {
            if ( !Occ() ) { PushPath( LUA, DirectPath{} ); return 4; }
            PushPath( LUA, Occ()->Compute( ArgVec( LUA, 1 ), ArgVec( LUA, 4 ), 0, LUA->IsType( 7, Type::Number ) ? int( LUA->GetNumber( 7 ) ) : 75 ) );
            return 4;
        }

        // pbs.SoundWhy( lx, ly, lz, sx, sy, sz, [level 75] ) -> table: how a sound at s reaches an ear at l (the
        // straight line through walls, bending round nearby corners, the ways through the sound
        // map's openings), for pbs_why. dB per band (low, mid, high).
        LUA_FUNCTION( SoundWhy )
        {
            const Vec3 l = ArgVec( LUA, 1 ), s = ArgVec( LUA, 4 );
            const int level = LUA->IsType( 7, Type::Number ) ? int( LUA->GetNumber( 7 ) ) : 75;
            auto db = []( float x ) { return 20.0 * std::log10( std::max( 1e-6f, x ) ); };
            auto bands = [ & ]( const char* name, const float v[ 3 ], bool isDb )
            {
                LUA->CreateTable();
                for ( int k = 0; k < 3; k++ ) { LUA->PushNumber( k + 1 ); LUA->PushNumber( isDb ? -double( v[ k ] ) : db( v[ k ] ) ); LUA->SetTable( -3 ); }
                LUA->SetField( -2, name );
            };
            LUA->CreateTable();
            LUA->PushNumber( UnitsToMetres( std::sqrt( Dot( s - l, s - l ) ) ) ); LUA->SetField( -2, "metres" );
            if ( Occ() && Occ()->HasWorld() )
            {
                const DirectPath p = Occ()->Compute( l, s, 0, level );
                LUA->PushNumber( p.occlusion ); LUA->SetField( -2, "visible" );
                bands( "throughWalls", p.transmission, false );
                LUA->PushBool( p.bent ); LUA->SetField( -2, "bent" );
                if ( p.bent )
                {
                    bands( "bend", p.bend, false );
                    LUA->PushNumber( UnitsToMetres( p.bendLength ) ); LUA->SetField( -2, "bendMetres" );
                }
            }
            if ( g_map.engine && g_map.engine->HasSoundMap() )
            {
                const soundmap::Propagation t = g_map.engine->Travel( l, s, level );
                LUA->PushBool( t.valid ); LUA->SetField( -2, "mapped" );
                LUA->PushNumber( t.listenerRegion + 1 ); LUA->SetField( -2, "yourRoom" );
                LUA->PushNumber( t.sourceRegion + 1 ); LUA->SetField( -2, "itsRoom" );
                LUA->CreateTable();
                for ( int w = 0; w < t.wayCount; w++ )
                {
                    LUA->PushNumber( w + 1 );
                    LUA->CreateTable();
                    LUA->PushNumber( UnitsToMetres( t.ways[ w ].length ) ); LUA->SetField( -2, "metres" );
                    LUA->PushNumber( t.ways[ w ].portals ); LUA->SetField( -2, "openings" );
                    bands( "loss", t.ways[ w ].loss, true );
                    LUA->SetTable( -3 );
                }
                LUA->SetField( -2, "ways" );
                const float e[ 3 ] = { std::sqrt( t.reverberant[ 0 ] ), std::sqrt( t.reverberant[ 1 ] ), std::sqrt( t.reverberant[ 2 ] ) };
                bands( "reverb", e, false );
            }
            return 1;
        }

        // pbs.HearThrough( lx, ly, lz, sx, sy, sz [, level] ) -> how much of a sound at s reaches an ear
        // at l, 0..1 (mid band, distance not included): straight, through walls and round corners.
        // level: walls take less from a loud one (75 when left out).
        LUA_FUNCTION( HearThrough )
        {
            if ( !Occ() || !Occ()->HasWorld() ) { LUA->PushNumber( 1.0 ); return 1; }
            const Vec3 l = ArgVec( LUA, 1 ), src = ArgVec( LUA, 4 );
            const DirectPath p = Occ()->Compute( l, src, 0, LUA->IsType( 7, Type::Number ) ? int( LUA->GetNumber( 7 ) ) : 75 );
            float t = p.transmission[ 1 ];
            if ( p.bent && p.bendLength > 1.0f )
            {
                const Vec3 d = src - l;
                const float b = p.bend[ 1 ] * std::min( 1.0f, std::sqrt( Dot( d, d ) ) / p.bendLength );
                t = std::min( 1.0f, std::sqrt( t * t + b * b ) );
            }
            LUA->PushNumber( double( p.occlusion + ( 1.0f - p.occlusion ) * t ) );
            return 1;
        }

        // pbs.HearOther( key, x, y, z [, group] ) -> the same for your own ears, with the ways through
        // the rooms and doors, worked out in the background: ask again as long as it sounds (key:
        // the entity it comes from).
        LUA_FUNCTION( HearOther )
        {
            const int group = LUA->IsType( 5, Type::Number ) ? int( LUA->GetNumber( 5 ) ) : 0;
            LUA->PushNumber( g_map.engine ? double( g_map.engine->HearOther( int( LUA->CheckNumber( 1 ) ), ArgVec( LUA, 2 ), group ) ) : 1.0 );
            return 1;
        }

        // pbs.OcclusionOf( handle ) -> occlusion, tLow, tMid, tHigh | nil
        LUA_FUNCTION( OcclusionOf )
        {
            const uint32_t h = uint32_t( LUA->CheckNumber( 1 ) );
            DirectPath p;
            if ( !Occ() || h == 0 || !Occ()->Result( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), p ) )
            {
                LUA->PushNil();
                return 1;
            }
            PushPath( LUA, p );
            return 4;
        }

        // pbs.SetOcclusionSettings{ enabled, thickness, samples, radius, rate, floor = {3}, bending, cornerSearch, early, things, walls }
        LUA_FUNCTION( SetOcclusionSettings )
        {
            LUA->CheckType( 1, Type::Table );
            OcclusionSettings s;
            s.enabled = TableBool( LUA, 1, "enabled", s.enabled );
            s.thickness = TableBool( LUA, 1, "thickness", s.thickness );
            s.samples = int( TableNumber( LUA, 1, "samples", float( s.samples ) ) );
            s.radiusMetres = TableNumber( LUA, 1, "radius", s.radiusMetres );
            s.rateHz = TableNumber( LUA, 1, "rate", s.rateHz );
            TableBands( LUA, 1, "floor", s.floor );
            s.bending = TableBool( LUA, 1, "bending", s.bending );
            s.cornerSearch = std::clamp( int( TableNumber( LUA, 1, "cornerSearch", float( s.cornerSearch ) ) ), 0, 1 );
            s.early = std::clamp( int( TableNumber( LUA, 1, "early", float( s.early ) ) ), int( EARLY_OFF ), int( EARLY_ALL ) );
            s.things = std::clamp( TableNumber( LUA, 1, "things", s.things ), 0.0f, 4.0f );
            s.through = std::clamp( TableNumber( LUA, 1, "through", s.through ), 0.0f, 4.0f );
            s.walls = TableBool( LUA, 1, "walls", s.walls );
            s.blocks = TableBool( LUA, 1, "blocks", s.blocks );
            s.farCorners = std::clamp( TableNumber( LUA, 1, "farCorners", s.farCorners ), 0.0f, 1.0f );
            if ( Occ() ) Occ()->SetSettings( s );
            return 0;
        }

        // pbs.OcclusionStats() -> table
        LUA_FUNCTION( OcclusionStatsLua )
        {
            LUA->CreateTable();
            if ( !Occ() ) return 1;
            const auto s = Occ()->Stats();
            LUA->PushBool( s.worldLoaded );              LUA->SetField( -2, "world" );
            LUA->PushNumber( double( s.updates ) );      LUA->SetField( -2, "updates" );
            LUA->PushNumber( s.lastPassMs );             LUA->SetField( -2, "lastPassMs" );
            LUA->PushNumber( s.maxPassMs );              LUA->SetField( -2, "maxPassMs" );
            LUA->PushNumber( s.activeSources );          LUA->SetField( -2, "sources" );
            LUA->PushNumber( s.objects );                LUA->SetField( -2, "objects" );
            LUA->PushNumber( s.earlyMs );                LUA->SetField( -2, "earlyMs" );
            LUA->PushNumber( s.wallMs );                 LUA->SetField( -2, "wallMs" );
            LUA->PushNumber( s.earlySurfaces );          LUA->SetField( -2, "earlySurfaces" );
            LUA->PushNumber( s.earlyPaths );             LUA->SetField( -2, "earlyPaths" );
            return 1;
        }

        // pbs.SetReverbSettings{ enabled, rays, bounces, duration, transition, rate, level, perSource }
        LUA_FUNCTION( SetReverbSettings )
        {
            LUA->CheckType( 1, Type::Table );
            ReflectionSettings s;
            s.enabled = TableBool( LUA, 1, "enabled", s.enabled );
            s.rays = int( TableNumber( LUA, 1, "rays", float( s.rays ) ) );
            s.bounces = int( TableNumber( LUA, 1, "bounces", float( s.bounces ) ) );
            s.duration = TableNumber( LUA, 1, "duration", s.duration );
            s.transition = TableNumber( LUA, 1, "transition", s.transition );
            s.rateHz = TableNumber( LUA, 1, "rate", s.rateHz );
            s.level = TableNumber( LUA, 1, "level", s.level );
            s.perSource = TableBool( LUA, 1, "perSource", s.perSource );
            s.farEcho = TableNumber( LUA, 1, "farEcho", s.farEcho );
            s.horizon = TableNumber( LUA, 1, "horizon", s.horizon );
            if ( Refl() ) Refl()->SetSettings( s );
            return 0;
        }

        // pbs.ReverbStats() -> table (nil fields when reverb isn't available)
        LUA_FUNCTION( ReverbStats )
        {
            LUA->CreateTable();
            if ( !Refl() ) return 1;
            const ReflectionStats s = Refl()->Stats();
            LUA->PushBool( s.sceneLoaded );            LUA->SetField( -2, "scene" );
            LUA->PushBool( Refl()->Active() );         LUA->SetField( -2, "active" );
            LUA->PushBool( s.embree );                 LUA->SetField( -2, "embree" );
            LUA->PushNumber( double( s.simulations ) ); LUA->SetField( -2, "simulations" );
            LUA->PushNumber( s.lastSimMs );            LUA->SetField( -2, "lastSimMs" );
            LUA->PushNumber( s.maxSimMs );             LUA->SetField( -2, "maxSimMs" );
            LUA->PushNumber( s.lastBuildMs );          LUA->SetField( -2, "buildMs" );
            LUA->PushNumber( Refl()->ObjectCount() );  LUA->SetField( -2, "objects" );
            LUA->PushNumber( s.spots );                LUA->SetField( -2, "spots" );
            LUA->PushNumber( s.farTaps );              LUA->SetField( -2, "farTaps" );
            LUA->PushNumber( s.farFirst );             LUA->SetField( -2, "farFirst" );
            LUA->PushNumber( s.farDb );                LUA->SetField( -2, "farDb" );
            LUA->CreateTable();
            for ( int b = 0; b < 3; b++ )
            {
                LUA->PushNumber( b + 1 );
                LUA->PushNumber( s.reverbTimes[ b ] );
                LUA->SetTable( -3 );
            }
            LUA->SetField( -2, "rt60" );
            return 1;
        }

        // pbs.ReverbImpulse(): send a click into the reverb and measure it (takes 3 s).
        // pbs.ReverbImpulseResult() -> { dB in 0-50 ms, 50-200 ms, 200-500 ms, 0.5-1 s, 1-2 s, 2-3 s } | nil
        LUA_FUNCTION( ReverbImpulse )
        {
            (void)LUA;
            if ( Refl() ) Refl()->RequestImpulse();
            return 0;
        }

        LUA_FUNCTION( ReverbImpulseResult )
        {
            float w[ 6 ];
            if ( !Refl() || !Refl()->ImpulseResult( w ) )
            {
                LUA->PushNil();
                return 1;
            }
            LUA->CreateTable();
            for ( int i = 0; i < 6; i++ )
            {
                LUA->PushNumber( i + 1 );
                LUA->PushNumber( w[ i ] );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        // pbs.SetPathingSettings{ enabled, spacing, height, visRange, pathRange, rate, validation }
        LUA_FUNCTION( SetPathingSettings )
        {
            LUA->CheckType( 1, Type::Table );
            PathingSettings s;
            s.enabled = TableBool( LUA, 1, "enabled", s.enabled );
            s.spacing = std::clamp( TableNumber( LUA, 1, "spacing", s.spacing ), 1.0f, 10.0f );
            s.height = std::clamp( TableNumber( LUA, 1, "height", s.height ), 0.5f, 3.0f );
            s.visRange = TableNumber( LUA, 1, "visRange", s.visRange );
            s.pathRange = TableNumber( LUA, 1, "pathRange", s.pathRange );
            s.rateHz = TableNumber( LUA, 1, "rate", s.rateHz );
            s.validation = TableBool( LUA, 1, "validation", s.validation );
            if ( Refl() ) Refl()->SetPathingSettings( s );
            return 0;
        }

        // pbs.BakeStatus() -> { phase, progress, probes, seconds, fromCache, error, cacheNote, ready }
        LUA_FUNCTION( BakeStatusLua )
        {
            LUA->CreateTable();
            if ( !Refl() ) return 1;
            const BakeStatus s = Refl()->GetBakeStatus();
            LUA->PushString( s.phase.c_str() );       LUA->SetField( -2, "phase" );
            LUA->PushNumber( s.progress );            LUA->SetField( -2, "progress" );
            LUA->PushNumber( s.probes );              LUA->SetField( -2, "probes" );
            LUA->PushNumber( s.seconds );             LUA->SetField( -2, "seconds" );
            LUA->PushBool( s.fromCache );             LUA->SetField( -2, "fromCache" );
            LUA->PushString( s.error.c_str() );       LUA->SetField( -2, "error" );
            LUA->PushString( s.cacheNote.c_str() );   LUA->SetField( -2, "cacheNote" );
            LUA->PushBool( Refl()->PathingReady() );  LUA->SetField( -2, "ready" );
            LUA->PushNumber( s.spacing );             LUA->SetField( -2, "spacing" );
            LUA->PushNumber( s.tileX );               LUA->SetField( -2, "tileX" );
            LUA->PushNumber( s.tileY );               LUA->SetField( -2, "tileY" );
            LUA->PushNumber( s.tileZ );               LUA->SetField( -2, "tileZ" );
            return 1;
        }

        // pbs.PathOf( handle ) -> eqLow, eqMid, eqHigh, W, Y, Z, X | nil
        LUA_FUNCTION( PathOf )
        {
            const uint32_t h = uint32_t( LUA->CheckNumber( 1 ) );
            PathResult r;
            if ( !Refl() || h == 0 || !Refl()->PathResultFor( ( h & 0xFFFF ) - 1, uint16_t( h >> 16 ), r ) )
            {
                LUA->PushNil();
                return 1;
            }
            for ( int k = 0; k < 3; k++ ) LUA->PushNumber( r.eq[ k ] );
            for ( int k = 0; k < 4; k++ ) LUA->PushNumber( r.sh[ k ] );
            return 7;
        }

        // pbs.ObjectModel( key, model, x, y, z, pitch, yaw, roll, group ): a moving brush model. group: the
        // entity it belongs to (its own sounds pass it).
        LUA_FUNCTION( ObjectModel )
        {
            const int key = int( LUA->CheckNumber( 1 ) ), model = int( LUA->CheckNumber( 2 ) );
            const geo::Transform t = ArgTransform( LUA, 3 );
            if ( Occ() ) Occ()->SetModelObject( key, model, t, LUA->IsType( 9, Type::Number ) ? int( LUA->GetNumber( 9 ) ) : 0 );
            if ( Refl() ) Refl()->SetModelObject( key, model, t );
            return 0;
        }

        // pbs.ObjectHulls( key, material, hulls, x, y, z, pitch, yaw, roll ): a moving prop.
        LUA_FUNCTION( ObjectHulls )
        {
            LUA->CheckType( 3, Type::Table );
            const int key = int( LUA->CheckNumber( 1 ) ), material = int( LUA->CheckNumber( 2 ) ) - 1;
            const auto hulls = ReadHulls( LUA, 3 );
            const geo::Transform t = ArgTransform( LUA, 4 );
            if ( Occ() ) Occ()->SetHullObject( key, hulls, material, t );
            if ( Refl() ) Refl()->SetHullObject( key, hulls, material, t );
            return 0;
        }

        // pbs.ObjectShape( name, material, hulls ): a model's shape, for any number of ObjectProp.
        LUA_FUNCTION( ObjectShape )
        {
            LUA->CheckType( 3, Type::Table );
            const std::string name = LUA->CheckString( 1 );
            const int material = int( LUA->CheckNumber( 2 ) ) - 1;
            if ( Occ() ) Occ()->SetShape( name, ReadHulls( LUA, 3 ), material );
            return 0;
        }

        // pbs.ObjectProp( key, shape, group, x, y, z, pitch, yaw, roll ) -> bool: a car, prop or part of a
        // contraption that blocks sound (the reverb leaves it out). false: ObjectShape first.
        LUA_FUNCTION( ObjectProp )
        {
            const int key = int( LUA->CheckNumber( 1 ) );
            const std::string shape = LUA->CheckString( 2 );
            const int group = int( LUA->CheckNumber( 3 ) );
            LUA->PushBool( Occ() && Occ()->SetShapeObject( key, shape, group, ArgTransform( LUA, 4 ) ) );
            return 1;
        }

        // pbs.SetOwnVehicle( group ): the vehicle you sit in blocks nothing for you (0 = none).
        LUA_FUNCTION( SetOwnVehicle )
        {
            const int group = int( LUA->CheckNumber( 1 ) );
            if ( Occ() ) Occ()->SetOwnGroup( group );
            return 0;
        }

        // pbs.ObjectMove( key, x, y, z, pitch, yaw, roll )
        LUA_FUNCTION( ObjectMove )
        {
            const int key = int( LUA->CheckNumber( 1 ) );
            const geo::Transform t = ArgTransform( LUA, 2 );
            if ( Occ() ) Occ()->MoveObject( key, t );
            if ( Refl() ) Refl()->MoveObject( key, t );
            return 0;
        }

        // pbs.ObjectRemove( key )
        LUA_FUNCTION( ObjectRemove )
        {
            const int key = int( LUA->CheckNumber( 1 ) );
            if ( Occ() ) Occ()->RemoveObject( key );
            if ( Refl() ) Refl()->RemoveObject( key );
            return 0;
        }
    }

    void RegisterMapFunctions( ILuaBase* LUA )
    {
        // The sound map reads the same world (soundmap_bindings.cpp).
        SoundMapSource source;
        source.world = []() -> std::shared_ptr<const geo::World> { return g_map.phase == int( MapPhase::Active ) ? g_map.world : nullptr; };
        source.materials = []() { return g_map.materials; };
        source.mapName = []() { return g_map.name; };
        source.dataFolder = []( const char* sub ) { return DataFolderW( sub ); };
        // The map file's own version: the lumps PBS reads from it (geometry, props, textures),
        // hashed when parsed. Drop 9 hashed the built world, which also holds prop shapes loaded
        // from the game; those can differ between sessions, so a saved sound map was thrown away as
        // "made for a different version of this map" (in-game test on Fazbear's Forgotten,
        // 2026-10-18).
        source.checksum = []( const geo::World& w )
        {
            if ( g_map.mapHash ) return g_map.mapHash;
            return cache::Hash( reinterpret_cast<const uint8_t*>( w.mesh.vertices.data() ), w.mesh.vertices.size() * sizeof( Vec3 ) );
        };
        source.mapSeeds = []()
        {
            std::vector<Vec3> seeds;
            if ( !g_map.bsp ) return seeds;
            for ( const Vec3& p : g_map.bsp->spawnPoints ) seeds.push_back( p + Vec3{ 0, 0, 40 } );
            for ( const auto& p : g_map.bsp->props ) seeds.push_back( p.origin + Vec3{ 0, 0, 16 } );
            for ( const auto& e : g_map.bsp->brushEntities )
                if ( e.model > 0 && size_t( e.model ) < g_map.bsp->models.size() )
                {
                    const auto& m = g_map.bsp->models[ size_t( e.model ) ];
                    seeds.push_back( ( m.mins + m.maxs ) * 0.5f + e.origin );
                }
            return seeds;
        };
        source.teleports = []()
        {
            std::vector<Vec3> at;
            if ( g_map.bsp ) for ( const Vec3& p : g_map.bsp->teleports ) at.push_back( p + Vec3{ 0, 0, 16 } );
            return at;
        };
        source.skyCameras = []() { return g_map.bsp ? g_map.bsp->skyCameras : std::vector<Vec3>{}; };
        source.areaPortals = []() { return g_map.bsp ? g_map.bsp->areaPortals : std::vector<geo::AreaPortal>{}; };
        source.onChange = []( std::shared_ptr<const soundmap::SoundMap> map, std::shared_ptr<const soundmap::Propagator> built )
        {
            if ( g_map.engine ) g_map.engine->SetSoundMap( std::move( map ), std::move( built ) );
        };
        source.setDoor = []( int door, float open ) { if ( g_map.engine ) g_map.engine->SetDoorOpen( door, open ); };
        SetSoundMapSource( source );
        RegisterSoundMapFunctions( LUA );

        struct Entry { const char* name; CFunc fn; };
        const Entry functions[] = {
            { "MapBegin", MapBegin }, { "MapLump", MapLump }, { "MapParse", MapParse }, { "MapPropModel", MapPropModel },
            { "MapBuild", MapBuild }, { "MapStatus", MapStatus }, { "MapCancel", MapCancel }, { "MapClear", MapClear },
            { "MapStats", MapStats }, { "MapSurfaces", MapSurfaces }, { "MapActivate", MapActivate }, { "MapSaveOBJ", MapSaveOBJ },
            { "MapTrace", MapTrace }, { "MapTraceInfo", MapTraceInfo }, { "MapInside", MapInside }, { "MapCrossings", MapCrossings },
            { "SoundWhy", SoundWhy }, { "OcclusionCompute", OcclusionCompute }, { "OcclusionOf", OcclusionOf }, { "SetOcclusionSettings", SetOcclusionSettings }, { "HearThrough", HearThrough }, { "HearOther", HearOther },
            { "OcclusionStats", OcclusionStatsLua }, { "SetReverbSettings", SetReverbSettings }, { "ReverbStats", ReverbStats }, { "ReverbImpulse", ReverbImpulse }, { "ReverbImpulseResult", ReverbImpulseResult },
            { "SetPathingSettings", SetPathingSettings }, { "BakeStatus", BakeStatusLua }, { "PathOf", PathOf },
            { "ObjectModel", ObjectModel }, { "ObjectHulls", ObjectHulls }, { "ObjectShape", ObjectShape }, { "ObjectProp", ObjectProp }, { "SetOwnVehicle", SetOwnVehicle }, { "ObjectMove", ObjectMove }, { "ObjectRemove", ObjectRemove },
        };
        for ( const Entry& e : functions )
        {
            LUA->PushCFunction( e.fn );
            LUA->SetField( -2, e.name );
        }
    }
}
