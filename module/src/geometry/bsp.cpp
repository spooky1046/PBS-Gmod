#include "bsp.h"
#include "lzma.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace pbs::geo
{
    namespace
    {
        constexpr size_t kMaxLump = size_t( 512 ) << 20;   // no real lump PBS reads comes near this

        // Bounds-checked little-endian reads from one lump.
        struct Reader
        {
            const uint8_t* data;
            size_t size;

            bool Has( size_t offset, size_t bytes ) const { return offset <= size && bytes <= size - offset; }

            template <typename T>
            T Get( size_t offset ) const
            {
                T v{};
                std::memcpy( &v, data + offset, sizeof( T ) );
                return v;
            }

            Vec3 GetVec( size_t offset ) const
            {
                return { Get<float>( offset ), Get<float>( offset + 4 ), Get<float>( offset + 8 ) };
            }
        };

        Reader At( const LumpData& lump ) { return { lump.bytes.data(), lump.bytes.size() }; }

        // Records of a fixed size; fails when the lump isn't a whole number of them.
        bool Count( const LumpData& lump, size_t stride, size_t& count, const char* name, std::string& error )
        {
            if ( lump.bytes.size() % stride != 0 )
            {
                error = std::string( name ) + " lump has a size that isn't a multiple of " + std::to_string( stride );
                return false;
            }
            count = lump.bytes.size() / stride;
            return true;
        }

        bool IsSpawnClass( const std::string& c )
        {
            return c == "info_player_start" || c == "info_player_deathmatch" || c == "info_player_combine" || c == "info_player_rebel" ||
                   c == "info_player_terrorist" || c == "info_player_counterterrorist" || c == "gmod_player_start" || c == "info_player_teamspawn";
        }

        // Entity keys and values are views into the lump (round 14: a string for every key and value,
        // and an output split into strings, took 30 ms of MapParse's frame on gm_boreas; now 9).
        bool SameNoCase( std::string_view a, const char* lowerCase )
        {
            const size_t n = std::strlen( lowerCase );
            if ( a.size() != n ) return false;
            for ( size_t i = 0; i < n; i++ )
                if ( std::tolower( static_cast<unsigned char>( a[ i ] ) ) != lowerCase[ i ] ) return false;
            return true;
        }
        std::string Lower( std::string_view s )
        {
            std::string o( s );
            for ( char& c : o ) c = char( std::tolower( static_cast<unsigned char>( c ) ) );
            return o;
        }
        // std::atoi and sscanf on a view: through a buffer on the stack, or a string when it is longer.
        int ToInt( std::string_view s )
        {
            char buf[ 32 ];
            if ( s.size() >= sizeof( buf ) ) return std::atoi( std::string( s ).c_str() );
            std::memcpy( buf, s.data(), s.size() );
            buf[ s.size() ] = 0;
            return std::atoi( buf );
        }
        Vec3 ToVec( std::string_view s )
        {
            Vec3 v;
            char buf[ 128 ];
            if ( s.size() >= sizeof( buf ) ) { std::sscanf( std::string( s ).c_str(), "%f %f %f", &v.x, &v.y, &v.z ); return v; }
            std::memcpy( buf, s.data(), s.size() );
            buf[ s.size() ] = 0;
            std::sscanf( buf, "%f %f %f", &v.x, &v.y, &v.z );
            return v;
        }

        // The entity lump: { "key" "value" ... } blocks. Brush entities are kept, and the
        // positions of the sky camera, the spawn points and the teleport destinations.
        void ParseEntities( const LumpData& lump, std::vector<BrushEntity>& out, Bsp& bsp )
        {
            const char* p = reinterpret_cast<const char*>( lump.bytes.data() );
            const char* end = p + lump.bytes.size();
            auto readQuoted = [ & ]( std::string_view& s ) -> bool
            {
                while ( p < end && *p != '"' && *p != '}' ) p++;
                if ( p >= end || *p != '"' ) return false;
                const char* start = ++p;
                const void* q = std::memchr( p, '"', size_t( end - p ) );
                if ( !q ) { p = end; return false; }
                p = static_cast<const char*>( q );
                s = std::string_view( start, size_t( p - start ) );
                p++;
                return true;
            };

            // Round 12: whom the map's outputs turn on and off ("target,input,param,delay,times",
            // fields split by commas or, in newer maps, ESC), lower case; a name may end in '*'.
            std::vector<std::string> toggles;
            // Beta9: the names trigger_teleport sends people to, and where every named entity is.
            std::vector<std::string> teleportTargets;
            std::unordered_map<std::string, Vec3> places;
            auto output = [ & ]( std::string_view v )
            {
                const char sep = v.find( '\x1b' ) != std::string_view::npos ? '\x1b' : ',';
                if ( std::count( v.begin(), v.end(), sep ) < 3 ) return;   // under 4 fields
                const size_t a = v.find( sep ), b = v.find( sep, a + 1 );
                const std::string_view target = v.substr( 0, a ), input = v.substr( a + 1, b - a - 1 );
                if ( target.empty() ) return;
                if ( SameNoCase( input, "enable" ) || SameNoCase( input, "disable" ) || SameNoCase( input, "toggle" ) ) toggles.push_back( Lower( target ) );
            };

            while ( p < end )
            {
                while ( p < end && *p != '{' ) p++;
                if ( p >= end ) break;
                p++;
                BrushEntity e;
                bool brush = false, placed = false;
                int portalNumber = -1;
                std::string_view target;
                std::string_view key, value;
                for ( ;; )
                {
                    while ( p < end && ( *p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ) ) p++;
                    if ( p >= end ) break;
                    if ( *p == '}' ) { p++; break; }
                    if ( !readQuoted( key ) || !readQuoted( value ) ) break;
                    if ( key == "classname" ) e.classname = value;
                    else if ( key == "targetname" ) e.targetname = value;
                    else if ( key == "origin" ) { e.origin = ToVec( value ); placed = true; }
                    else if ( key == "angles" ) e.angles = ToVec( value );
                    else if ( SameNoCase( key, "solidity" ) ) e.solidity = ToInt( value );   // Hammer writes "Solidity"
                    else if ( key == "portalnumber" ) portalNumber = ToInt( value );
                    else if ( key == "target" ) target = value;
                    else if ( key == "model" && value.size() > 1 && value[ 0 ] == '*' )
                    {
                        e.model = ToInt( value.substr( 1 ) );
                        brush = true;
                    }
                    else if ( SameNoCase( key, "startdisabled" ) ) e.toggled = ToInt( value ) != 0;
                    else output( value );
                }
                if ( e.classname == "sky_camera" ) bsp.skyCameras.push_back( e.origin );
                else if ( IsSpawnClass( e.classname ) ) bsp.spawnPoints.push_back( e.origin );
                else if ( ( e.classname == "func_areaportal" || e.classname == "func_areaportalwindow" ) && portalNumber > 0 )
                {
                    AreaPortal a;
                    a.key = portalNumber;
                    a.window = e.classname == "func_areaportalwindow";
                    a.target = std::string( target );
                    bsp.areaPortals.push_back( std::move( a ) );
                }
                else if ( e.classname == "trigger_teleport" && !target.empty() ) teleportTargets.push_back( Lower( target ) );
                // point_teleport brings its target to itself.
                else if ( placed && ( e.classname == "info_teleport_destination" || e.classname == "point_teleport" ) ) bsp.teleports.push_back( e.origin );
                if ( placed && !e.targetname.empty() && e.classname != "info_teleport_destination" ) places.emplace( Lower( e.targetname ), e.origin );
                if ( brush && e.model > 0 ) out.push_back( std::move( e ) );
            }
            // A trigger_teleport may name any entity (granny_house_remake: info_targets).
            std::sort( teleportTargets.begin(), teleportTargets.end() );
            teleportTargets.erase( std::unique( teleportTargets.begin(), teleportTargets.end() ), teleportTargets.end() );
            for ( const std::string& t : teleportTargets )
                if ( const auto at = places.find( t ); at != places.end() ) bsp.teleports.push_back( at->second );
            if ( toggles.empty() ) return;
            std::sort( toggles.begin(), toggles.end() );
            toggles.erase( std::unique( toggles.begin(), toggles.end() ), toggles.end() );
            for ( BrushEntity& e : out )
            {
                if ( e.toggled || e.targetname.empty() ) continue;
                const std::string name = Lower( e.targetname );
                for ( const std::string& t : toggles )
                    if ( t == name || ( t.back() == '*' && name.compare( 0, t.size() - 1, t, 0, t.size() - 1 ) == 0 ) ) { e.toggled = true; break; }
            }
        }

        // Static props from the game lump's 'sprp' entry (gamebspfile.h).
        void ParseStaticProps( const LumpData& lump, Bsp& out )
        {
            const Reader r = At( lump );
            if ( !r.Has( 0, 4 ) ) return;
            const int count = r.Get<int32_t>( 0 );
            constexpr int32_t kSprp = ( 's' << 24 ) | ( 'p' << 16 ) | ( 'r' << 8 ) | 'p';
            for ( int i = 0; i < count && r.Has( 4 + size_t( i ) * 16, 16 ); i++ )
            {
                const size_t e = 4 + size_t( i ) * 16;
                if ( r.Get<int32_t>( e ) != kSprp ) continue;
                const uint16_t flags = r.Get<uint16_t>( e + 4 );
                const int version = r.Get<uint16_t>( e + 6 );
                const int64_t fileofs = r.Get<int32_t>( e + 8 );
                const int64_t filelen = r.Get<int32_t>( e + 12 );
                out.staticPropVersion = version;
                const int64_t start = fileofs - lump.fileOffset;   // offsets are from the start of the file
                // Packed (flag 1), filelen is the size it unpacks to; it ends somewhere before the lump does.
                std::vector<uint8_t> plain;
                const uint8_t* bytes = r.data + std::max<int64_t>( start, 0 );
                if ( start >= 0 && ( flags & 1 ) && size_t( start ) < lump.bytes.size() )
                {
                    if ( !UnpackLump( bytes, lump.bytes.size() - size_t( start ), kMaxLump, plain ) || plain.size() < 12 )
                    {
                        out.warnings.push_back( "the compressed static props are damaged: props are left out" );
                        return;
                    }
                    bytes = plain.data();
                }
                else if ( start < 0 || filelen < 12 || !r.Has( size_t( start ), size_t( filelen ) ) )
                {
                    out.warnings.push_back( "static prop lump is outside the game lump" );
                    return;
                }
                const Reader s{ bytes, plain.empty() ? size_t( filelen ) : plain.size() };
                size_t o = 0;
                const int dictCount = s.Get<int32_t>( o ); o += 4;
                if ( dictCount < 0 || !s.Has( o, size_t( dictCount ) * 128 + 4 ) ) return;
                for ( int d = 0; d < dictCount; d++ )
                {
                    const char* name = reinterpret_cast<const char*>( s.data + o + size_t( d ) * 128 );
                    out.propModels.emplace_back( name, strnlen( name, 128 ) );
                }
                o += size_t( dictCount ) * 128;
                const int leafCount = s.Get<int32_t>( o ); o += 4;
                if ( leafCount < 0 || !s.Has( o, size_t( leafCount ) * 2 + 4 ) ) return;
                o += size_t( leafCount ) * 2;
                const int propCount = s.Get<int32_t>( o ); o += 4;
                if ( propCount <= 0 ) return;
                const size_t stride = ( s.size - o ) / size_t( propCount );
                if ( stride < 32 )
                {
                    out.warnings.push_back( "static prop records are too small" );
                    return;
                }
                for ( int pi = 0; pi < propCount; pi++ )
                {
                    const size_t q = o + size_t( pi ) * stride;
                    StaticProp p;
                    p.origin = s.GetVec( q );
                    p.angles = s.GetVec( q + 12 );
                    p.model = s.Get<uint16_t>( q + 24 );
                    p.solid = s.Get<uint8_t>( q + 30 );
                    if ( p.model < int( out.propModels.size() ) ) out.props.push_back( p );
                }
                return;
            }
        }
    }

    namespace
    {
        bool SameName( const std::string& a, const std::string& b )
        {
            if ( a.size() != b.size() ) return false;
            for ( size_t i = 0; i < a.size(); i++ )
                if ( std::tolower( static_cast<unsigned char>( a[ i ] ) ) != std::tolower( static_cast<unsigned char>( b[ i ] ) ) ) return false;
            return true;
        }

        // The outlines of the areaportal entities (ParseEntities listed them): lump 21 holds each
        // portal once per side (dareaportal_t: portal key, other area, first clip vertex, vertex
        // count, plane; 12 bytes, Source SDK 2013 bspfile.h), lump 41 the vertices. Optional: a
        // damaged lump leaves the map without them (they only refine the bake).
        void ParseAreaPortals( const LumpData& portalsLump, const LumpData& vertsLump, Bsp& out )
        {
            if ( out.areaPortals.empty() ) return;
            if ( portalsLump.bytes.size() % 12 != 0 || vertsLump.bytes.size() % 12 != 0 )
            {
                if ( !portalsLump.bytes.empty() ) out.warnings.push_back( "areaportal lumps damaged: areaportals left out" );
                out.areaPortals.clear();
                return;
            }
            const Reader r = At( portalsLump ), v = At( vertsLump );
            const size_t records = portalsLump.bytes.size() / 12, verts = vertsLump.bytes.size() / 12;
            std::vector<AreaPortal> kept;
            for ( AreaPortal& a : out.areaPortals )
            {
                for ( size_t k = 0; k < records; k++ )
                {
                    if ( int( r.Get<uint16_t>( k * 12 ) ) != a.key ) continue;
                    const size_t first = r.Get<uint16_t>( k * 12 + 4 ), n = r.Get<uint16_t>( k * 12 + 6 );
                    const int32_t plane = r.Get<int32_t>( k * 12 + 8 );
                    if ( n < 3 || first + n > verts ) break;
                    for ( size_t i = 0; i < n; i++ ) a.polygon.push_back( v.GetVec( ( first + i ) * 12 ) );
                    // Its plane's normal (Newell's method on the outline; the plane lump as a check).
                    Vec3 nrm;
                    for ( size_t i = 0; i < n; i++ )
                    {
                        const Vec3 p = a.polygon[ i ], q = a.polygon[ ( i + 1 ) % n ];
                        nrm.x += ( p.y - q.y ) * ( p.z + q.z );
                        nrm.y += ( p.z - q.z ) * ( p.x + q.x );
                        nrm.z += ( p.x - q.x ) * ( p.y + q.y );
                    }
                    const float len = std::sqrt( Dot( nrm, nrm ) );
                    if ( len < 1e-3f )
                    {
                        if ( plane >= 0 && size_t( plane ) < out.planes.size() ) nrm = out.planes[ size_t( plane ) ].normal;
                        else { a.polygon.clear(); break; }
                    }
                    else nrm = nrm * ( 1.0f / len );
                    a.normal = nrm;
                    break;
                }
                if ( a.polygon.size() < 3 ) continue;
                // A func_areaportal opens and shuts with the door it names (every brush entity of
                // that name: double doors share one). A window's target is only a fade brush.
                if ( !a.window && !a.target.empty() )
                    for ( const BrushEntity& e : out.brushEntities )
                        if ( e.model > 0 && size_t( e.model ) < out.models.size() && SameName( e.targetname, a.target ) )
                            a.targetBoxes.push_back( { out.models[ size_t( e.model ) ].mins + e.origin, out.models[ size_t( e.model ) ].maxs + e.origin } );
                kept.push_back( std::move( a ) );
            }
            out.areaPortals = std::move( kept );
        }
    }

    const std::string& Bsp::SideTexture( const BrushSide& side ) const
    {
        static const std::string kNone;
        if ( side.texinfo < 0 || side.texinfo >= int( texinfo.size() ) ) return kNone;
        const int td = texinfo[ size_t( side.texinfo ) ].texdata;
        if ( td < 0 || td >= int( texdataName.size() ) ) return kNone;
        const int n = texdataName[ size_t( td ) ];
        return n >= 0 && n < int( textureNames.size() ) ? textureNames[ size_t( n ) ] : kNone;
    }

    int Bsp::SideFlags( const BrushSide& side ) const
    {
        if ( side.texinfo < 0 || side.texinfo >= int( texinfo.size() ) ) return 0;
        return texinfo[ size_t( side.texinfo ) ].flags;
    }

    bool ParseBsp( int version, const std::array<LumpData, kNumLumps>& lumps, Bsp& out, std::string& error )
    {
        // A compressed map (bspzip -repack): its packed lumps unpacked first, then as any other.
        auto packed = [ & ]( int idx ) { return idx != LUMP_GAME_LUMP && lumps[ size_t( idx ) ].uncompressedSize != 0 && !lumps[ size_t( idx ) ].bytes.empty(); };
        if ( std::any_of( std::begin( kNeededLumps ), std::end( kNeededLumps ), packed ) || std::any_of( std::begin( kOptionalLumps ), std::end( kOptionalLumps ), packed ) )
        {
            std::array<LumpData, kNumLumps> plain;
            auto take = [ & ]( int idx, bool needed ) -> bool
            {
                const LumpData& from = lumps[ size_t( idx ) ];
                LumpData& to = plain[ size_t( idx ) ];
                if ( !packed( idx ) ) { to = from; return true; }
                to.fileOffset = from.fileOffset;
                to.version = from.version;
                return UnpackLump( from.bytes.data(), from.bytes.size(), kMaxLump, to.bytes ) || !needed;
            };
            for ( int idx : kNeededLumps )
                if ( !take( idx, true ) ) { error = "lump " + std::to_string( idx ) + " is compressed and damaged"; return false; }
            for ( int idx : kOptionalLumps ) take( idx, false );
            return ParseBsp( version, plain, out, error );
        }
        out = Bsp{};
        out.version = version;
        if ( version < 19 || version > 21 )
        {
            error = "unsupported BSP version " + std::to_string( version );
            return false;
        }
        size_t n = 0;

        // Planes.
        {
            const LumpData& l = lumps[ LUMP_PLANES ];
            if ( !Count( l, 20, n, "plane", error ) ) return false;
            const Reader r = At( l );
            out.planes.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.planes[ i ] = { r.GetVec( i * 20 ), r.Get<float>( i * 20 + 12 ) };
        }

        // Texture names: texdata -> string table -> string data.
        {
            const LumpData& td = lumps[ LUMP_TEXDATA ];
            if ( !Count( td, 32, n, "texdata", error ) ) return false;
            out.texdataName.resize( n );
            const Reader r = At( td );
            for ( size_t i = 0; i < n; i++ ) out.texdataName[ i ] = r.Get<int32_t>( i * 32 + 12 );

            const LumpData& table = lumps[ LUMP_TEXDATA_STRING_TABLE ];
            const LumpData& data = lumps[ LUMP_TEXDATA_STRING_DATA ];
            size_t names = 0;
            if ( !Count( table, 4, names, "texdata string table", error ) ) return false;
            const Reader t = At( table );
            out.textureNames.resize( names );
            for ( size_t i = 0; i < names; i++ )
            {
                const int32_t ofs = t.Get<int32_t>( i * 4 );
                if ( ofs < 0 || size_t( ofs ) >= data.bytes.size() ) continue;
                const char* s = reinterpret_cast<const char*>( data.bytes.data() + ofs );
                out.textureNames[ i ].assign( s, strnlen( s, data.bytes.size() - size_t( ofs ) ) );
            }
        }

        // Texinfo.
        {
            const LumpData& l = lumps[ LUMP_TEXINFO ];
            if ( !Count( l, 72, n, "texinfo", error ) ) return false;
            const Reader r = At( l );
            out.texinfo.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.texinfo[ i ] = { r.Get<int32_t>( i * 72 + 64 ), r.Get<int32_t>( i * 72 + 68 ) };
        }

        // Brushes and sides.
        {
            const LumpData& l = lumps[ LUMP_BRUSHES ];
            if ( !Count( l, 12, n, "brush", error ) ) return false;
            const Reader r = At( l );
            out.brushes.resize( n );
            for ( size_t i = 0; i < n; i++ )
                out.brushes[ i ] = { r.Get<int32_t>( i * 12 ), r.Get<int32_t>( i * 12 + 4 ), r.Get<uint32_t>( i * 12 + 8 ) };

            const LumpData& sl = lumps[ LUMP_BRUSHSIDES ];
            if ( !Count( sl, 8, n, "brush side", error ) ) return false;
            const Reader s = At( sl );
            out.sides.resize( n );
            for ( size_t i = 0; i < n; i++ )
            {
                BrushSide& b = out.sides[ i ];
                b.plane = s.Get<uint16_t>( i * 8 );
                b.texinfo = s.Get<int16_t>( i * 8 + 2 );
                b.dispinfo = s.Get<int16_t>( i * 8 + 4 );
                b.bevel = s.Get<uint8_t>( i * 8 + 6 ) != 0;   // a short in v20, a byte (+ "thin") in v21
            }
            for ( const Brush& b : out.brushes )
            {
                if ( b.firstSide < 0 || b.numSides < 0 || size_t( b.firstSide ) + size_t( b.numSides ) > out.sides.size() )
                {
                    error = "a brush refers to sides that don't exist";
                    return false;
                }
            }
            for ( const BrushSide& b : out.sides )
            {
                if ( b.plane >= out.planes.size() )
                {
                    error = "a brush side refers to a plane that doesn't exist";
                    return false;
                }
            }
        }

        // Models, nodes, leafs: which brushes belong to which model.
        {
            const LumpData& ml = lumps[ LUMP_MODELS ];
            if ( !Count( ml, 48, n, "model", error ) ) return false;
            const Reader m = At( ml );
            out.models.resize( n );
            for ( size_t i = 0; i < n; i++ )
                out.models[ i ] = { m.GetVec( i * 48 ), m.GetVec( i * 48 + 12 ), m.GetVec( i * 48 + 24 ), m.Get<int32_t>( i * 48 + 36 ) };

            const LumpData& nl = lumps[ LUMP_NODES ];
            if ( !Count( nl, 32, n, "node", error ) ) return false;
            const Reader nr = At( nl );
            out.nodes.resize( n );
            for ( size_t i = 0; i < n; i++ )
                out.nodes[ i ] = { nr.Get<int32_t>( i * 32 ), { nr.Get<int32_t>( i * 32 + 4 ), nr.Get<int32_t>( i * 32 + 8 ) } };

            const LumpData& ll = lumps[ LUMP_LEAFS ];
            const size_t leafStride = ll.version == 0 ? 56 : 32;   // version 0 carries ambient light cubes
            if ( !Count( ll, leafStride, n, "leaf", error ) ) return false;
            const Reader lr = At( ll );
            out.leafs.resize( n );
            for ( size_t i = 0; i < n; i++ )
                out.leafs[ i ] = { lr.Get<uint32_t>( i * leafStride ), lr.Get<uint16_t>( i * leafStride + 24 ), lr.Get<uint16_t>( i * leafStride + 26 ) };

            const LumpData& lb = lumps[ LUMP_LEAFBRUSHES ];
            if ( !Count( lb, 2, n, "leaf brush", error ) ) return false;
            const Reader br = At( lb );
            out.leafBrushes.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.leafBrushes[ i ] = br.Get<uint16_t>( i * 2 );

            out.modelBrushes.resize( out.models.size() );
            std::vector<char> visitedNode( out.nodes.size(), 0 );
            for ( size_t mi = 0; mi < out.models.size(); mi++ )
            {
                std::unordered_set<int> seen;
                std::vector<int> stack{ out.models[ mi ].headnode };
                while ( !stack.empty() )
                {
                    const int node = stack.back();
                    stack.pop_back();
                    if ( node < 0 )
                    {
                        const int leaf = -1 - node;
                        if ( leaf >= int( out.leafs.size() ) ) continue;
                        const Leaf& L = out.leafs[ size_t( leaf ) ];
                        for ( int k = 0; k < L.numLeafBrushes; k++ )
                        {
                            const size_t lbi = size_t( L.firstLeafBrush ) + size_t( k );
                            if ( lbi >= out.leafBrushes.size() ) break;
                            const int brush = out.leafBrushes[ lbi ];
                            if ( brush < int( out.brushes.size() ) && seen.insert( brush ).second ) out.modelBrushes[ mi ].push_back( brush );
                        }
                        continue;
                    }
                    if ( node >= int( out.nodes.size() ) || visitedNode[ size_t( node ) ] ) continue;
                    visitedNode[ size_t( node ) ] = 1;
                    stack.push_back( out.nodes[ size_t( node ) ].children[ 0 ] );
                    stack.push_back( out.nodes[ size_t( node ) ].children[ 1 ] );
                }
            }
        }

        // Vertices, edges, faces: only needed for displacement corners.
        {
            const LumpData& vl = lumps[ LUMP_VERTEXES ];
            if ( !Count( vl, 12, n, "vertex", error ) ) return false;
            const Reader vr = At( vl );
            out.vertices.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.vertices[ i ] = vr.GetVec( i * 12 );

            const LumpData& el = lumps[ LUMP_EDGES ];
            if ( !Count( el, 4, n, "edge", error ) ) return false;
            const Reader er = At( el );
            out.edges.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.edges[ i ] = { er.Get<uint16_t>( i * 4 ), er.Get<uint16_t>( i * 4 + 2 ) };

            const LumpData& sl = lumps[ LUMP_SURFEDGES ];
            if ( !Count( sl, 4, n, "surfedge", error ) ) return false;
            const Reader sr = At( sl );
            out.surfEdges.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.surfEdges[ i ] = sr.Get<int32_t>( i * 4 );

            const LumpData& fl = lumps[ LUMP_FACES ];
            if ( !Count( fl, 56, n, "face", error ) ) return false;
            const Reader fr = At( fl );
            out.faces.resize( n );
            for ( size_t i = 0; i < n; i++ )
                out.faces[ i ] = { fr.Get<int32_t>( i * 56 + 4 ), fr.Get<int16_t>( i * 56 + 8 ), fr.Get<int16_t>( i * 56 + 10 ), fr.Get<int16_t>( i * 56 + 12 ) };
        }

        // Displacements.
        {
            const LumpData& dl = lumps[ LUMP_DISPINFO ];
            if ( !Count( dl, 176, n, "dispinfo", error ) ) return false;
            const Reader dr = At( dl );
            out.dispInfos.resize( n );
            for ( size_t i = 0; i < n; i++ )
            {
                DispInfo& d = out.dispInfos[ i ];
                d.start = dr.GetVec( i * 176 );
                d.vertStart = dr.Get<int32_t>( i * 176 + 12 );
                d.power = dr.Get<int32_t>( i * 176 + 20 );
                d.contents = dr.Get<uint32_t>( i * 176 + 32 );
                d.mapFace = dr.Get<uint16_t>( i * 176 + 36 );
            }
            const LumpData& vl = lumps[ LUMP_DISP_VERTS ];
            if ( !Count( vl, 20, n, "displacement vertex", error ) ) return false;
            const Reader vr = At( vl );
            out.dispVerts.resize( n );
            for ( size_t i = 0; i < n; i++ ) out.dispVerts[ i ] = { vr.GetVec( i * 20 ), vr.Get<float>( i * 20 + 12 ) };
        }

        ParseEntities( lumps[ LUMP_ENTITIES ], out.brushEntities, out );
        ParseStaticProps( lumps[ LUMP_GAME_LUMP ], out );
        ParseAreaPortals( lumps[ LUMP_AREAPORTALS ], lumps[ LUMP_CLIPPORTALVERTS ], out );
        return true;
    }

    bool ParseBspFile( const std::vector<uint8_t>& file, Bsp& out, std::string& error )
    {
        const Reader r{ file.data(), file.size() };
        if ( !r.Has( 0, 8 + kNumLumps * 16 ) || std::memcmp( file.data(), "VBSP", 4 ) != 0 )
        {
            error = "not a VBSP file";
            return false;
        }
        const int version = r.Get<int32_t>( 4 );
        std::array<LumpData, kNumLumps> lumps;
        for ( int idx : kNeededLumps )
        {
            const size_t h = 8 + size_t( idx ) * 16;
            LumpData& l = lumps[ size_t( idx ) ];
            const int32_t ofs = r.Get<int32_t>( h ), len = r.Get<int32_t>( h + 4 );
            l.fileOffset = ofs;
            l.version = r.Get<int32_t>( h + 8 );
            l.uncompressedSize = r.Get<int32_t>( h + 12 );
            if ( ofs < 0 || len < 0 || !r.Has( size_t( ofs ), size_t( len ) ) )
            {
                error = "lump " + std::to_string( idx ) + " is outside the file";
                return false;
            }
            l.bytes.assign( file.begin() + ofs, file.begin() + ofs + len );
        }
        for ( int idx : kOptionalLumps )
        {
            const size_t h = 8 + size_t( idx ) * 16;
            LumpData& l = lumps[ size_t( idx ) ];
            const int32_t ofs = r.Get<int32_t>( h ), len = r.Get<int32_t>( h + 4 );
            if ( ofs < 0 || len <= 0 || !r.Has( size_t( ofs ), size_t( len ) ) ) continue;
            l.fileOffset = ofs;
            l.version = r.Get<int32_t>( h + 8 );
            l.uncompressedSize = r.Get<int32_t>( h + 12 );
            l.bytes.assign( file.begin() + ofs, file.begin() + ofs + len );
        }
        return ParseBsp( version, lumps, out, error );
    }
}
