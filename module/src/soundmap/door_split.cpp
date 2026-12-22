#include "door_split.h"

#include "../engine/coords.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numeric>
#include <unordered_map>
#include <unordered_set>

namespace pbs::soundmap
{
    namespace
    {
        constexpr uint32_t kRoom = 0xFFFFu;
        constexpr uint32_t kBarrier = 1u << 29, kSideA = 1u << 30, kSideB = 1u << 31;
        constexpr uint32_t kMarks = kBarrier | kSideA | kSideB;
        constexpr int kFace[ 6 ][ 3 ] = { { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 } };

        float Axis( Vec3 v, int k ) { return k == 0 ? v.x : ( k == 1 ? v.y : v.z ); }
        void SetAxis( Vec3& v, int k, float f ) { ( k == 0 ? v.x : ( k == 1 ? v.y : v.z ) ) = f; }

        uint64_t Key( int x, int y, int z ) { return ( uint64_t( uint32_t( x ) ) << 42 ) | ( uint64_t( uint32_t( y ) ) << 21 ) | uint64_t( uint32_t( z ) ); }
        void Unkey( uint64_t k, int& x, int& y, int& z ) { x = int( k >> 42 ); y = int( ( k >> 21 ) & 0x1FFFFFu ); z = int( k & 0x1FFFFFu ); }

        struct Leaf
        {
            int door = -1;
            int axis = 0;
            Vec3 lo, hi;
            float area = 0.0f;                      // of its face, units^2
        };

        struct Grid
        {
            const DoorSplitGrid& g;
            uint32_t* At( int x, int y, int z ) const
            {
                if ( x < 0 || y < 0 || z < 0 || x >= g.nx || y >= g.ny || z >= g.nz ) return nullptr;
                return g.label( x, y, z );
            }
            uint32_t* At( uint64_t k ) const { int x, y, z; Unkey( k, x, y, z ); return At( x, y, z ); }
            int Cell( float p, int k ) const { return int( std::floor( ( p - Axis( g.origin, k ) ) / g.voxel ) ); }
            int Size( int k ) const { return k == 0 ? g.nx : ( k == 1 ? g.ny : g.nz ); }

            // Voxels whose centre lies in the leaf's box grown by `plane` in its plane and to at
            // least a voxel (plus a unit) across it.
            void Range( const Leaf& l, float plane, int r0[ 3 ], int r1[ 3 ] ) const
            {
                const float v = g.voxel;
                for ( int k = 0; k < 3; k++ )
                {
                    const float lo = Axis( l.lo, k ), hi = Axis( l.hi, k );
                    const float grow = k == l.axis ? std::max( 0.0f, 0.5f * v - 0.5f * ( hi - lo ) ) + 1.0f : plane;
                    const float o = Axis( g.origin, k );
                    r0[ k ] = std::max( 0, int( std::ceil( ( lo - grow - o ) / v - 0.5f ) ) );
                    r1[ k ] = std::min( Size( k ) - 1, int( std::floor( ( hi + grow - o ) / v - 0.5f ) ) );
                }
            }
        };

        // Marks the air voxels of a leaf's range as barrier; returns how many it marked (and adds
        // them to `marked`). Voxels already barrier count in `already`.
        uint64_t MarkBarrier( const Grid& grid, const Leaf& l, float plane, std::vector<uint64_t>& marked, uint64_t* already = nullptr )
        {
            int r0[ 3 ], r1[ 3 ];
            grid.Range( l, plane, r0, r1 );
            uint64_t n = 0;
            for ( int z = r0[ 2 ]; z <= r1[ 2 ]; z++ )
                for ( int y = r0[ 1 ]; y <= r1[ 1 ]; y++ )
                    for ( int x = r0[ 0 ]; x <= r1[ 0 ]; x++ )
                    {
                        uint32_t* w = grid.At( x, y, z );
                        if ( !w ) continue;
                        if ( *w & kBarrier ) { if ( already ) ( *already )++; continue; }
                        *w |= kBarrier;
                        marked.push_back( Key( x, y, z ) );
                        n++;
                    }
            return n;
        }

        struct UnionFind
        {
            std::vector<int> parent;
            explicit UnionFind( size_t n ) : parent( n ) { std::iota( parent.begin(), parent.end(), 0 ); }
            int Find( int a )
            {
                while ( parent[ size_t( a ) ] != a ) { parent[ size_t( a ) ] = parent[ size_t( parent[ size_t( a ) ] ) ]; a = parent[ size_t( a ) ]; }
                return a;
            }
            void Join( int a, int b ) { a = Find( a ); b = Find( b ); if ( a != b ) parent[ size_t( b ) ] = a; }
        };

        bool Overlap( Vec3 alo, Vec3 ahi, Vec3 blo, Vec3 bhi, float grow )
        {
            return alo.x - grow <= bhi.x && blo.x - grow <= ahi.x && alo.y - grow <= bhi.y && blo.y - grow <= ahi.y && alo.z - grow <= bhi.z && blo.z - grow <= ahi.z;
        }

        // Groups of leaves that touch (within `grow`): one door. Returns, per group, its leaf indices.
        std::vector<std::vector<int>> Groups( const std::vector<Vec3>& lo, const std::vector<Vec3>& hi, const std::vector<int>& members, float grow )
        {
            UnionFind uf( members.size() );
            for ( size_t i = 0; i < members.size(); i++ )
                for ( size_t j = i + 1; j < members.size(); j++ )
                    if ( Overlap( lo[ size_t( members[ i ] ) ], hi[ size_t( members[ i ] ) ], lo[ size_t( members[ j ] ) ], hi[ size_t( members[ j ] ) ], grow ) ) uf.Join( int( i ), int( j ) );
            std::unordered_map<int, size_t> index;
            std::vector<std::vector<int>> out;
            for ( size_t i = 0; i < members.size(); i++ )
            {
                const int root = uf.Find( int( i ) );
                auto [ it, added ] = index.try_emplace( root, out.size() );
                if ( added ) out.emplace_back();
                out[ it->second ].push_back( members[ i ] );
            }
            return out;
        }

        // Gives a piece of `room` to the room it touches most (one doorway, not two halves of one).
        // Returns how many voxels changed hands: none when it is a pocket of its own.
        uint64_t ToNeighbour( const Grid& grid, const std::vector<uint64_t>& piece, uint32_t room, std::vector<uint64_t>& count )
        {
            std::unordered_map<uint32_t, uint64_t> touches;
            for ( uint64_t k : piece )
            {
                int x, y, z;
                Unkey( k, x, y, z );
                for ( const auto& f : kFace )
                {
                    const uint32_t* w = grid.At( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] );
                    const uint32_t next = w ? ( *w & kRoom ) : 0;
                    if ( next != 0 && next != room && next < count.size() ) touches[ next ]++;
                }
            }
            uint32_t to = 0;
            uint64_t best = 0;
            for ( const auto& [ t, faces ] : touches )
                if ( faces > best || ( faces == best && t < to ) ) { best = faces; to = t; }
            if ( to == 0 ) return 0;
            uint64_t given = 0;
            for ( uint64_t k : piece )
            {
                uint32_t* w = grid.At( k );
                if ( !w || ( *w & kRoom ) != room ) continue;
                count[ room ]--;
                count[ to ]++;
                *w = ( *w & ~kRoom ) | to;
                given++;
            }
            return given;
        }

        // After a shut door sealed one side off (round 13; toska's elevators): a room that lies on both
        // sides, with a room's worth on the sealed side and a small piece (under minVoxels) beyond, keeps
        // the sealed part and gives its piece beyond to the room it touches most (a piece no other room
        // touches stays). `other` is the unsealed side's flood. Returns how many voxels it gave.
        uint64_t GiveAway( const Grid& grid, const std::vector<std::pair<uint32_t, uint64_t>>& order, const std::unordered_map<uint32_t, uint64_t>& inWall,
                           std::vector<uint64_t>& count, const std::vector<uint64_t>& other, uint64_t minVoxels )
        {
            uint64_t given = 0;
            for ( const auto& [ room, n ] : order )
            {
                if ( room == 0 || room >= count.size() || n < minVoxels ) continue;
                const auto wi = inWall.find( room );
                const uint64_t wallN = wi != inWall.end() ? wi->second : 0;
                if ( n + wallN >= count[ room ] ) continue;
                const uint64_t beyond = count[ room ] - n - wallN;
                if ( beyond >= minVoxels ) continue;
                // The piece: what of this room the unsealed side reaches without crossing a door.
                std::vector<uint64_t> piece;
                std::unordered_set<uint64_t> seen;
                for ( uint64_t k : other )
                {
                    const uint32_t* w = grid.At( k );
                    if ( !w || ( *w & kBarrier ) || ( *w & kRoom ) != room || !seen.insert( k ).second ) continue;
                    piece.push_back( k );
                }
                for ( size_t h = 0; h < piece.size() && piece.size() <= minVoxels + 64; h++ )
                {
                    int x, y, z;
                    Unkey( piece[ h ], x, y, z );
                    for ( const auto& f : kFace )
                    {
                        const uint32_t* w = grid.At( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] );
                        if ( !w || ( *w & kBarrier ) || ( *w & kRoom ) != room ) continue;
                        const uint64_t k = Key( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] );
                        if ( seen.insert( k ).second ) piece.push_back( k );
                    }
                }
                if ( piece.empty() || piece.size() > minVoxels + 64 ) continue;
                given += ToNeighbour( grid, piece, room, count );
            }
            return given;
        }
    }

    namespace
    {
        // The thin axis of a box that could be a leaf: at most 0.35 of its middle side thick (or at
        // most 24 units), its middle side at least `minMid`.
        int ThinAxis( const Door& door, float minMid )
        {
            const Vec3 s = door.maxs - door.mins;
            const float e[ 3 ] = { s.x, s.y, s.z };
            if ( e[ 0 ] < 0.0f || e[ 1 ] < 0.0f || e[ 2 ] < 0.0f ) return -1;
            int t = 0;
            for ( int k = 1; k < 3; k++ ) if ( e[ k ] < e[ t ] ) t = k;
            const float mid = std::min( e[ ( t + 1 ) % 3 ], e[ ( t + 2 ) % 3 ] );
            if ( mid < minMid ) return -1;
            return e[ t ] <= std::max( 0.35f * mid, 24.0f ) ? t : -1;
        }
    }

    int DoorLeafAxis( const Door& door )
    {
        return ThinAxis( door, 32.0f );
    }

    std::vector<int> DoorLeafAxes( const std::vector<Door>& doors )
    {
        std::vector<int> axes( doors.size(), -1 );
        std::vector<int> narrow;                 // narrow leaves, waiting for their partner
        for ( size_t d = 0; d < doors.size(); d++ )
        {
            axes[ d ] = DoorLeafAxis( doors[ d ] );
            if ( axes[ d ] < 0 )
            {
                const int t = ThinAxis( doors[ d ], 12.0f );
                if ( t >= 0 ) narrow.push_back( int( d ) );
            }
        }
        if ( narrow.empty() ) return axes;
        // Doors that touch a narrow leaf and share its thin axis belong to it (two 24-unit halves of
        // an elevator's door): their boxes together are the door. A narrow leaf alone is a hatch, a
        // grate or a window's shutter; it is left as it was.
        std::vector<int> members, axisOf( doors.size(), -1 );
        for ( size_t d = 0; d < doors.size(); d++ )
        {
            axisOf[ d ] = axes[ d ] >= 0 ? axes[ d ] : ThinAxis( doors[ d ], 12.0f );
            if ( axisOf[ d ] >= 0 ) members.push_back( int( d ) );
        }
        UnionFind uf( doors.size() );
        for ( size_t i = 0; i < members.size(); i++ )
            for ( size_t j = i + 1; j < members.size(); j++ )
            {
                const Door& a = doors[ size_t( members[ i ] ) ];
                const Door& b = doors[ size_t( members[ j ] ) ];
                if ( axisOf[ size_t( members[ i ] ) ] != axisOf[ size_t( members[ j ] ) ] ) continue;
                if ( Overlap( a.mins, a.maxs, b.mins, b.maxs, 2.0f ) ) uf.Join( members[ i ], members[ j ] );
            }
        std::unordered_map<int, std::pair<Vec3, Vec3>> boxes;
        for ( int d : members )
        {
            const int root = uf.Find( d );
            auto [ it, added ] = boxes.try_emplace( root, Vec3{ 1e30f, 1e30f, 1e30f }, Vec3{ -1e30f, -1e30f, -1e30f } );
            Vec3& lo = it->second.first;
            Vec3& hi = it->second.second;
            lo = { std::min( lo.x, doors[ size_t( d ) ].mins.x ), std::min( lo.y, doors[ size_t( d ) ].mins.y ), std::min( lo.z, doors[ size_t( d ) ].mins.z ) };
            hi = { std::max( hi.x, doors[ size_t( d ) ].maxs.x ), std::max( hi.y, doors[ size_t( d ) ].maxs.y ), std::max( hi.z, doors[ size_t( d ) ].maxs.z ) };
        }
        for ( int d : narrow )
        {
            const int t = axisOf[ size_t( d ) ];
            const auto it = boxes.find( uf.Find( d ) );
            if ( it == boxes.end() ) continue;
            const Vec3 s = it->second.second - it->second.first;
            const float e[ 3 ] = { s.x, s.y, s.z };
            // The door it makes with its partners, not the leaf alone, must be wide enough.
            if ( e[ ( t + 1 ) % 3 ] >= 32.0f && e[ ( t + 2 ) % 3 ] >= 32.0f ) axes[ size_t( d ) ] = t;
        }
        return axes;
    }

    DoorSplitResult SplitRoomsAtDoors( const DoorSplitGrid& g, const std::vector<Door>& doors, const DoorSplitSettings& set,
                                       uint32_t rooms, std::vector<DoorCut>& cuts, const std::atomic<bool>* cancel )
    {
        DoorSplitResult result;
        result.rooms = rooms;
        const auto start = std::chrono::steady_clock::now();
        if ( doors.empty() || !g.label || g.voxel <= 0.0f ) return result;
        const Grid grid{ g };
        const float v = g.voxel;
        const float vm = v * kMetresPerUnit;
        const uint64_t minVoxels = uint64_t( std::ceil( set.minRegionM3 / ( vm * vm * vm ) ) );

        // Leaves: thin door boxes inside the grid.
        std::vector<Leaf> leaves;
        const std::vector<int> axes = DoorLeafAxes( doors );
        for ( size_t d = 0; d < doors.size(); d++ )
        {
            const int axis = axes[ d ];
            if ( axis < 0 ) continue;
            Leaf l;
            l.door = int( d );
            l.axis = axis;
            l.lo = doors[ d ].mins;
            l.hi = doors[ d ].maxs;
            const Vec3 s = l.hi - l.lo;
            l.area = ( s.x * s.y * s.z ) / std::max( 1.0f, Axis( s, axis ) );
            leaves.push_back( l );
        }
        if ( leaves.empty() ) return result;

        // Every shut leaf is a wall while the floods run.
        std::vector<uint64_t> barrier;
        std::vector<uint64_t> leafVoxels( leaves.size(), 0 );
        for ( size_t i = 0; i < leaves.size(); i++ )
        {
            uint64_t shared = 0;
            leafVoxels[ i ] = MarkBarrier( grid, leaves[ i ], 0.5f * v, barrier, &shared ) + shared;
        }

        // Doors: leaves that touch (grown half a voxel, as their walls are).
        std::vector<Vec3> lo( leaves.size() ), hi( leaves.size() );
        std::vector<int> all( leaves.size() );
        for ( size_t i = 0; i < leaves.size(); i++ ) { lo[ i ] = leaves[ i ].lo; hi[ i ] = leaves[ i ].hi; all[ i ] = int( i ); }
        const std::vector<std::vector<int>> groups = Groups( lo, hi, all, 0.5f * v );

        std::vector<uint64_t> total;            // voxels per room, counted when first needed
        auto counts = [ & ]() -> std::vector<uint64_t>&
        {
            if ( total.empty() )
            {
                total.assign( size_t( rooms ) + 1, 0 );
                if ( g.forEach ) g.forEach( [ & ]( uint32_t& w ) { const uint32_t r = w & kRoom; if ( r < total.size() ) total[ r ]++; } );
            }
            return total;
        };

        std::vector<uint64_t> qa, qb, extension;
        uint64_t budget = set.totalCap;
        for ( const std::vector<int>& group : groups )
        {
            if ( cancel && cancel->load( std::memory_order_relaxed ) ) break;
            if ( budget == 0 || rooms >= 65000 ) break;
            // The door's main leaf (the largest) gives its plane.
            int main = group[ 0 ];
            for ( int i : group ) if ( leaves[ size_t( i ) ].area > leaves[ size_t( main ) ].area ) main = i;
            const int axis = leaves[ size_t( main ) ].axis;

            // Seeds on both sides: a 3 x 3 grid over each leaf's face, just beyond its wall.
            // within: only that room's voxels (0: any room's).
            auto seed = [ & ]( std::vector<uint64_t>& q, uint32_t mark, uint32_t other, uint32_t within = 0 ) -> bool   // false: the sides touch already
            {
                for ( int i : group )
                {
                    const Leaf& l = leaves[ size_t( i ) ];
                    if ( l.axis != axis ) continue;   // a leaf across the door's plane (an L-shaped gate): wall only
                    const int t = l.axis, a = ( t + 1 ) % 3, b = ( t + 2 ) % 3;
                    const float half = 0.5f * ( Axis( l.hi, t ) - Axis( l.lo, t ) ), mid = 0.5f * ( Axis( l.hi, t ) + Axis( l.lo, t ) );
                    const float wall = std::max( half, 0.5f * v ) + 1.0f;
                    const float side = mark == kSideA ? -1.0f : 1.0f;
                    for ( int ia = 0; ia < 3; ia++ )
                        for ( int ib = 0; ib < 3; ib++ )
                        {
                            Vec3 p;
                            SetAxis( p, a, Axis( l.lo, a ) + ( float( ia ) + 0.5f ) / 3.0f * ( Axis( l.hi, a ) - Axis( l.lo, a ) ) );
                            SetAxis( p, b, Axis( l.lo, b ) + ( float( ib ) + 0.5f ) / 3.0f * ( Axis( l.hi, b ) - Axis( l.lo, b ) ) );
                            for ( int step = 0; step < 3; step++ )
                            {
                                SetAxis( p, t, mid + side * ( wall + 0.5f * v + float( step ) * v ) );
                                const int x = grid.Cell( p.x, 0 ), y = grid.Cell( p.y, 1 ), z = grid.Cell( p.z, 2 );
                                uint32_t* w = grid.At( x, y, z );
                                if ( !w ) continue;                 // a wall or prop there: further out
                                if ( *w & kBarrier ) continue;      // another leaf's wall
                                if ( within && ( *w & kRoom ) != within ) break;
                                if ( *w & other ) return false;
                                if ( !( *w & mark ) ) { *w |= mark; q.push_back( Key( x, y, z ) ); }
                                break;
                            }
                        }
                }
                return true;
            };
            auto clearSides = [ & ]()
            {
                for ( uint64_t k : qa ) if ( uint32_t* w = grid.At( k ) ) *w &= ~( kSideA | kSideB );
                for ( uint64_t k : qb ) if ( uint32_t* w = grid.At( k ) ) *w &= ~( kSideA | kSideB );
                qa.clear();
                qb.clear();
            };
            // Both sides at once, the smaller front first: 1 side A is sealed off, 2 side B, 0 they meet.
            auto flood = [ & ]( uint32_t within = 0 ) -> int
            {
                qa.clear();
                qb.clear();
                if ( !seed( qa, kSideA, kSideB, within ) || !seed( qb, kSideB, kSideA, within ) || qa.empty() || qb.empty() ) return 0;
                size_t ha = 0, hb = 0;
                const uint64_t cap = std::min( set.floodCap, budget );
                for ( ;; )
                {
                    const size_t ra = qa.size() - ha, rb = qb.size() - hb;
                    if ( ra == 0 ) return 1;
                    if ( rb == 0 ) return 2;
                    const bool doA = ra <= rb;
                    std::vector<uint64_t>& q = doA ? qa : qb;
                    const uint32_t mine = doA ? kSideA : kSideB, theirs = doA ? kSideB : kSideA;
                    int x, y, z;
                    Unkey( q[ doA ? ha++ : hb++ ], x, y, z );
                    for ( const auto& f : kFace )
                    {
                        const int xx = x + f[ 0 ], yy = y + f[ 1 ], zz = z + f[ 2 ];
                        uint32_t* w = grid.At( xx, yy, zz );
                        if ( !w || ( *w & ( kBarrier | mine ) ) || ( within && ( *w & kRoom ) != within ) ) continue;
                        if ( *w & theirs ) return 0;
                        *w |= mine;
                        q.push_back( Key( xx, yy, zz ) );
                    }
                    if ( qa.size() + qb.size() > cap ) return 0;
                }
            };
            // Only where the door's two sides are one room.
            std::vector<uint32_t> both;   // the rooms on both sides
            {
                qa.clear();
                qb.clear();
                const bool apart = seed( qa, kSideA, kSideB ) && seed( qb, kSideB, kSideA );
                bool shared = !apart;   // the seeds touch: one room round the door's edge
                if ( apart )
                    for ( uint64_t ka : qa )
                    {
                        const uint32_t r = *grid.At( ka ) & kRoom;
                        if ( std::find( both.begin(), both.end(), r ) != both.end() ) continue;
                        for ( uint64_t kb : qb ) if ( ( *grid.At( kb ) & kRoom ) == r ) { shared = true; both.push_back( r ); break; }
                    }
                std::sort( both.begin(), both.end() );
                const bool sides = !qa.empty() && !qb.empty();
                clearSides();
                if ( !shared || !sides ) continue;
            }
            result.doorsTried++;

            // The door's cut, once it sealed (1 side A, 2 side B): of every room, or `within` one. Returns
            // whether it changed anything.
            float cover = 1.0f;
            auto cutAt = [ & ]( int sealed, uint32_t within ) -> bool
            {
                // The sealed side: each room in it that also lies beyond the door gives its part here
                // (and the door's own wall voxels of that room) to a new room.
                const std::vector<uint64_t>& side = sealed == 1 ? qa : qb;
                std::vector<uint64_t>& count = counts();
                // The door's own wall voxels (its leaves' ranges, a closed gap included) that touch the
                // sealed side: they join it, so the doorway is the door's (and the gap's) face, and
                // nothing of the wall beside the building or over its roof comes along.
                const uint32_t sealedMark = sealed == 1 ? kSideA : kSideB;
                std::vector<uint64_t> wall;
                for ( int i : group )
                {
                    int r0[ 3 ], r1[ 3 ];
                    grid.Range( leaves[ size_t( i ) ], 0.5f * v + ( cover < 1.0f ? set.gapUnits : 0.0f ), r0, r1 );
                    for ( int z = r0[ 2 ]; z <= r1[ 2 ]; z++ )
                        for ( int y = r0[ 1 ]; y <= r1[ 1 ]; y++ )
                            for ( int x = r0[ 0 ]; x <= r1[ 0 ]; x++ )
                            {
                                const uint32_t* w = grid.At( x, y, z );
                                if ( !w || !( *w & kBarrier ) ) continue;
                                bool touches = false;
                                for ( const auto& f : kFace )
                                    if ( const uint32_t* n = grid.At( x + f[ 0 ], y + f[ 1 ], z + f[ 2 ] ); n && ( *n & sealedMark ) ) { touches = true; break; }
                                if ( touches ) wall.push_back( Key( x, y, z ) );
                            }
                }
                std::sort( wall.begin(), wall.end() );
                wall.erase( std::unique( wall.begin(), wall.end() ), wall.end() );
                std::unordered_map<uint32_t, uint64_t> here, inWall;
                for ( uint64_t k : side ) here[ *grid.At( k ) & kRoom ]++;
                for ( uint64_t k : wall ) inWall[ *grid.At( k ) & kRoom ]++;
                std::unordered_map<uint32_t, uint32_t> renamed;
                std::vector<std::pair<uint32_t, uint64_t>> order( here.begin(), here.end() );
                std::sort( order.begin(), order.end() );
                // The door's cut, from the box of its leaves; rooms that meet across it are linked to it.
                auto addCut = [ & ]()
                {
                    DoorCut cut;
                    cut.axis = axis;
                    cut.cover = std::clamp( cover, 0.0f, 1.0f );
                    cut.mins = { 1e30f, 1e30f, 1e30f };
                    cut.maxs = { -1e30f, -1e30f, -1e30f };
                    const float grow = 0.5f * v + ( cover < 1.0f ? set.gapUnits : 0.0f );
                    for ( int i : group )
                    {
                        const Leaf& l = leaves[ size_t( i ) ];
                        cut.doors.push_back( l.door );
                        cut.mins = { std::min( cut.mins.x, l.lo.x ), std::min( cut.mins.y, l.lo.y ), std::min( cut.mins.z, l.lo.z ) };
                        cut.maxs = { std::max( cut.maxs.x, l.hi.x ), std::max( cut.maxs.y, l.hi.y ), std::max( cut.maxs.z, l.hi.z ) };
                    }
                    for ( int k = 0; k < 3; k++ )
                    {
                        if ( k == axis ) continue;
                        SetAxis( cut.mins, k, Axis( cut.mins, k ) - grow );
                        SetAxis( cut.maxs, k, Axis( cut.maxs, k ) + grow );
                    }
                    cuts.push_back( std::move( cut ) );
                };
                // Within one room, a small piece cut off by the door (the strip of lobby in front of a row
                // of doors, which the hall behind them took in) goes to the room it lies in.
                if ( within && here[ within ] < minVoxels )
                {
                    std::vector<uint64_t> piece = side;
                    for ( uint64_t k : wall ) if ( ( *grid.At( k ) & kRoom ) == within ) piece.push_back( k );
                    if ( within >= count.size() || piece.size() >= count[ within ] || ToNeighbour( grid, piece, within, count ) == 0 ) return false;
                    result.cuts++;
                    addCut();
                    return true;
                }
                for ( const auto& [ room, n ] : order )
                {
                    if ( room == 0 || room >= count.size() || n < minVoxels || rooms >= 65000 ) continue;
                    // Only a room that goes on beyond the door, by a room's worth.
                    const uint64_t wallN = inWall.count( room ) ? inWall[ room ] : 0;
                    if ( n + wallN >= count[ room ] || count[ room ] - n - wallN < minVoxels ) continue;
                    renamed[ room ] = ++rooms;
                    count.push_back( 0 );
                }
                if ( !renamed.empty() )
                {
                    auto rename = [ & ]( uint32_t* w )
                    {
                        auto it = renamed.find( *w & kRoom );
                        if ( it == renamed.end() ) return;
                        count[ *w & kRoom ]--;
                        count[ it->second ]++;
                        *w = ( *w & ~kRoom ) | it->second;
                    };
                    for ( uint64_t k : side ) rename( grid.At( k ) );
                    // The door's wall voxels join the sealed side, so the doorway is on its far face.
                    for ( uint64_t k : wall ) rename( grid.At( k ) );
                    result.cuts += uint32_t( renamed.size() );
                    addCut();
                    return true;
                }
                if ( GiveAway( grid, order, inWall, count, sealed == 1 ? qb : qa, minVoxels ) > 0 )
                {
                    // No piece of a room's worth lies beyond the door, but a small one does (the strip of
                    // corridor an elevator's car took in): it goes to the rooms beside it.
                    result.cuts++;
                    addCut();
                    return true;
                }
                return false;
            };
            int sealed = flood();
            uint64_t flooded = qa.size() + qb.size();
            bool local = false;
            if ( !sealed )
            {
                // Another way round, through other rooms (a cinema's hall with a second way in): the door
                // still parts the room it stands in when that room alone has no way round it. Before
                // beta11 it did not, so the hall ran on into the lobby, and shutting its doors shut nothing.
                clearSides();
                for ( uint32_t room : both )
                {
                    const int side = flood( room );
                    flooded += qa.size() + qb.size();
                    if ( side && cutAt( side, room ) ) local = true;
                    clearSides();
                }
                if ( local ) result.sealedInRoom++;
            }
            if ( !sealed && !local && set.gapUnits > 0.0f )
            {
                // A gap beside the door: closed for a second try.
                clearSides();
                extension.clear();
                uint64_t leafAir = 0;
                for ( int i : group ) leafAir += leafVoxels[ size_t( i ) ];
                for ( int i : group ) MarkBarrier( grid, leaves[ size_t( i ) ], 0.5f * v + set.gapUnits, extension );
                // The gap: closed voxels in the opening, i.e. with only air between them and the door
                // in its plane (not the open air beside a wall or over a roof, which the closing also
                // takes in).
                uint64_t gap = 0;
                for ( uint64_t k : extension )
                {
                    int p[ 3 ];
                    Unkey( k, p[ 0 ], p[ 1 ], p[ 2 ] );
                    bool open = false;
                    for ( int i : group )
                    {
                        int r0[ 3 ], r1[ 3 ];
                        grid.Range( leaves[ size_t( i ) ], 0.5f * v, r0, r1 );
                        int q[ 3 ] = { p[ 0 ], p[ 1 ], p[ 2 ] };
                        bool blocked = false;
                        for ( int step = 0; step < 64 && !blocked; step++ )
                        {
                            int far = -1, farD = 0;
                            for ( int a = 0; a < 3; a++ )
                            {
                                const int d = q[ a ] < r0[ a ] ? r0[ a ] - q[ a ] : ( q[ a ] > r1[ a ] ? q[ a ] - r1[ a ] : 0 );
                                if ( d > farD ) { farD = d; far = a; }
                            }
                            if ( far < 0 ) break;   // at the leaf
                            q[ far ] += q[ far ] < r0[ far ] ? 1 : -1;
                            blocked = grid.At( q[ 0 ], q[ 1 ], q[ 2 ] ) == nullptr;
                        }
                        if ( !blocked ) { open = true; break; }
                    }
                    gap += open ? 1 : 0;
                }
                // None in the opening: what leaks goes round the door some other way; no cut.
                cover = gap == 0 ? 0.0f : float( double( leafAir ) / double( std::max<uint64_t>( 1, leafAir + gap ) ) );
                if ( cover >= set.minCover )
                {
                    sealed = flood();
                    flooded += qa.size() + qb.size();
                }
                if ( sealed ) result.sealedWithGap++;
            }
            budget = budget > flooded ? budget - flooded : 0;
            result.voxelsFlooded += flooded;
            if ( sealed || local ) result.sealed++;
            if ( sealed ) cutAt( sealed, 0 );
            clearSides();
            for ( uint64_t k : extension ) if ( uint32_t* w = grid.At( k ) ) *w &= ~kBarrier;
            extension.clear();
        }
        for ( uint64_t k : barrier ) if ( uint32_t* w = grid.At( k ) ) *w &= ~kMarks;
        result.rooms = rooms;
        result.seconds = std::chrono::duration<double>( std::chrono::steady_clock::now() - start ).count();
        return result;
    }

    uint32_t AddDoorways( SoundMap& map, const geo::World& world )
    {
        map.LinkDoors();
        const float v = map.voxel;
        if ( map.doors.empty() || map.regions.empty() || v <= 0.0f ) return 0;
        std::vector<char> linked( map.doors.size(), 0 );
        for ( const Portal& p : map.portals ) for ( int d : p.doors ) if ( d >= 0 && size_t( d ) < linked.size() ) linked[ size_t( d ) ] = 1;
        const std::vector<int> axes = DoorLeafAxes( map.doors );

        std::vector<Vec3> lo( map.doors.size() ), hi( map.doors.size() );
        std::vector<int> leaves;
        for ( size_t d = 0; d < map.doors.size(); d++ )
        {
            lo[ d ] = map.doors[ d ].mins;
            hi[ d ] = map.doors[ d ].maxs;
            if ( axes[ d ] >= 0 ) leaves.push_back( int( d ) );
        }
        uint32_t made = 0;
        std::unordered_set<int> taken;   // openings given to a door here: not the next one's
        for ( const std::vector<int>& group : Groups( lo, hi, leaves, std::min( 16.0f, 0.5f * v ) ) )
        {
            bool has = false;
            for ( int d : group ) has = has || linked[ size_t( d ) ];
            if ( has ) continue;
            const int axis = axes[ size_t( group[ 0 ] ) ];
            DoorCut cut;
            cut.axis = axis;
            cut.mins = { 1e30f, 1e30f, 1e30f };
            cut.maxs = { -1e30f, -1e30f, -1e30f };
            bool flat = true;
            for ( int d : group )
            {
                flat = flat && axes[ size_t( d ) ] == axis;
                cut.doors.push_back( d );
                cut.mins = { std::min( cut.mins.x, lo[ size_t( d ) ].x ), std::min( cut.mins.y, lo[ size_t( d ) ].y ), std::min( cut.mins.z, lo[ size_t( d ) ].z ) };
                cut.maxs = { std::max( cut.maxs.x, hi[ size_t( d ) ].x ), std::max( cut.maxs.y, hi[ size_t( d ) ].y ), std::max( cut.maxs.z, hi[ size_t( d ) ].z ) };
            }
            if ( !flat ) continue;   // leaves across each other: no one opening
            const int ku = ( axis + 1 ) % 3, kv = ( axis + 2 ) % 3;
            const Vec3 size = cut.maxs - cut.mins, mid = ( cut.maxs + cut.mins ) * 0.5f;
            // Straight through it, at 5 x 5 places over it, outwards both ways (at most three cubes: a
            // thick wall): the room on each side. The same one on both, when its cubes run on through
            // the door: then the first other room behind the door, or in front of it.
            constexpr int kAcross = 5;
            std::unordered_map<uint64_t, int> votes;   // ( room behind, room in front )
            for ( int iu = 0; iu < kAcross; iu++ )
                for ( int iv = 0; iv < kAcross; iv++ )
                {
                    Vec3 q = mid;
                    SetAxis( q, ku, Axis( cut.mins, ku ) + ( float( iu ) + 0.5f ) / kAcross * Axis( size, ku ) );
                    SetAxis( q, kv, Axis( cut.mins, kv ) + ( float( iv ) + 0.5f ) / kAcross * Axis( size, kv ) );
                    auto room = [ & ]( int side, float t, Vec3& at ) -> int
                    {
                        at = q;
                        SetAxis( at, axis, Axis( mid, axis ) + ( side ? 1.0f : -1.0f ) * ( 0.5f * Axis( size, axis ) + 1.0f + t ) );
                        const Vec3 g = at - map.origin;
                        const int id = map.VoxelRegion( int( std::floor( g.x / v ) ), int( std::floor( g.y / v ) ), int( std::floor( g.z / v ) ) );
                        return id > 0 && size_t( id ) <= map.regions.size() ? id - 1 : -1;
                    };
                    int found[ 2 ] = { -1, -1 };
                    Vec3 end[ 2 ];
                    for ( int side = 0; side < 2; side++ )
                        for ( float t = 0.0f; t <= 3.0f * v && found[ side ] < 0; t += 0.5f * v ) found[ side ] = room( side, t, end[ side ] );
                    if ( found[ 0 ] < 0 || found[ 1 ] < 0 ) continue;
                    for ( float t = 0.5f * v; t <= 2.0f * v && found[ 0 ] == found[ 1 ]; t += 0.5f * v )
                        for ( int side = 0; side < 2; side++ )
                        {
                            Vec3 at;
                            const int r = room( side, t, at );
                            if ( r < 0 || r == found[ side ] ) continue;
                            found[ side ] = r;
                            end[ side ] = at;
                            break;
                        }
                    if ( found[ 0 ] == found[ 1 ] ) continue;
                    if ( world.FirstHit( end[ 0 ], end[ 1 ] ) < 1.0f || world.FirstHit( end[ 1 ], end[ 0 ] ) < 1.0f ) continue;
                    votes[ ( uint64_t( uint32_t( found[ 0 ] ) ) << 32 ) | uint32_t( found[ 1 ] ) ]++;
                }
            uint64_t best = 0;
            int most = 0, clear = 0;
            for ( const auto& [ key, n ] : votes )
            {
                clear += n;
                if ( n > most || ( n == most && key < best ) ) { most = n; best = key; }
            }
            // A fifth of the door's box clear, or it covers no opening to speak of (a leaf that stands
            // open against a wall, a board over a brick wall).
            if ( clear * 5 < kAcross * kAcross ) continue;
            Portal p;
            p.a = int( best >> 32 );
            p.b = int( best & 0xFFFFFFFFu );
            p.center = mid;
            SetAxis( p.normal, axis, 1.0f );
            const float wu = Axis( size, ku ), wv = Axis( size, kv );
            SetAxis( p.axisU, wu >= wv ? ku : kv, 1.0f );
            SetAxis( p.axisV, wu >= wv ? kv : ku, 1.0f );
            p.width = std::max( wu, wv );
            p.height = std::min( wu, wv );
            p.area = wu * wv * kMetresPerUnit * kMetresPerUnit * float( clear ) / float( kAcross * kAcross );
            p.saddle = 0.5f * p.height;
            // The cubes found this opening, but up to three of them beside the door, turned or cut short
            // (an elevator's at 32-unit cubes): it is the door's, so it moves to the door.
            int there = -1;
            float nearest = 3.0f * v;
            bool other = false;   // a bigger opening between the same rooms right here: the door isn't their only way
            for ( int qi : map.regions[ size_t( p.a ) ].portals )
            {
                const Portal& q = map.portals[ size_t( qi ) ];
                if ( q.a != p.b && q.b != p.b ) continue;
                Vec3 d = q.center - mid;
                // A much bigger one that the door stands in, wherever in it.
                if ( q.area > 2.5f * wu * wv * kMetresPerUnit * kMetresPerUnit )
                {
                    const float du = std::max( 0.0f, std::fabs( Dot( d, q.axisU ) ) - 0.5f * q.width ), dv = std::max( 0.0f, std::fabs( Dot( d, q.axisV ) ) - 0.5f * q.height ), dn = Dot( d, q.normal );
                    if ( du * du + dv * dv + dn * dn < 9.0f * v * v ) { other = true; continue; }
                }
                if ( q.doorCover > 0.0f || !q.doors.empty() || taken.count( qi ) ) continue;
                for ( int k = 0; k < 3; k++ ) SetAxis( d, k, std::max( 0.0f, std::fabs( Axis( d, k ) ) - 0.5f * Axis( size, k ) ) );
                const float dist = std::sqrt( Dot( d, d ) );
                if ( dist >= nearest ) continue;
                if ( q.area > 2.5f * wu * wv * kMetresPerUnit * kMetresPerUnit ) { other = true; continue; }
                nearest = dist;
                there = qi;
            }
            if ( there >= 0 )
            {
                Portal& q = map.portals[ size_t( there ) ];
                if ( q.a != p.a ) { std::swap( p.a, p.b ); p.normal = p.normal * -1.0f; }
                p.areaportal = q.areaportal;
                p.areaportalDoors = q.areaportalDoors;
                q = p;
                taken.insert( there );
            }
            else
            {
                if ( other ) continue;
                const int index = int( map.portals.size() );
                map.portals.push_back( p );
                taken.insert( index );
                for ( int r : { p.a, p.b } )
                {
                    map.regions[ size_t( r ) ].portals.push_back( index );
                    map.regions[ size_t( r ) ].openings += p.area;
                }
            }
            // Shut, its door seals it (LinkDoors marks the doorway from the cut).
            map.doorCuts.push_back( std::move( cut ) );
            made++;
        }
        if ( made ) map.LinkDoors();
        return made;
    }

    void SoundMap::LinkDoors( float coverageMin )
    {
        // A doorway that a shut door cut at this bake: how much of it the door covers (kept in the file).
        for ( Portal& p : portals )
        {
            if ( doorCuts.empty() ) break;
            p.doorCover = 0.0f;
            for ( const DoorCut& cut : doorCuts )
            {
                if ( std::fabs( Axis( p.normal, cut.axis ) ) < 0.7f ) continue;
                bool inside = true;
                for ( int k = 0; k < 3 && inside; k++ )
                {
                    const float grow = k == cut.axis ? 1.5f * voxel : 0.5f * voxel;
                    inside = Axis( p.center, k ) >= Axis( cut.mins, k ) - grow && Axis( p.center, k ) <= Axis( cut.maxs, k ) + grow;
                }
                if ( inside ) p.doorCover = std::max( p.doorCover, cut.cover );
            }
        }

        // Doors: leaves that touch (double doors, a shutter's parts) link together.
        std::vector<Vec3> lo( doors.size() ), hi( doors.size() );
        std::vector<int> valid;
        for ( size_t d = 0; d < doors.size(); d++ )
        {
            lo[ d ] = doors[ d ].mins;
            hi[ d ] = doors[ d ].maxs;
            if ( hi[ d ].x >= lo[ d ].x && hi[ d ].y >= lo[ d ].y && hi[ d ].z >= lo[ d ].z ) valid.push_back( int( d ) );
        }
        const std::vector<std::vector<int>> groups = Groups( lo, hi, valid, std::min( 16.0f, 0.5f * voxel ) );
        std::vector<Vec3> glo( groups.size() ), ghi( groups.size() );
        for ( size_t gi = 0; gi < groups.size(); gi++ )
        {
            glo[ gi ] = { 1e30f, 1e30f, 1e30f };
            ghi[ gi ] = { -1e30f, -1e30f, -1e30f };
            for ( int d : groups[ gi ] )
            {
                glo[ gi ] = { std::min( glo[ gi ].x, lo[ size_t( d ) ].x ), std::min( glo[ gi ].y, lo[ size_t( d ) ].y ), std::min( glo[ gi ].z, lo[ size_t( d ) ].z ) };
                ghi[ gi ] = { std::max( ghi[ gi ].x, hi[ size_t( d ) ].x ), std::max( ghi[ gi ].y, hi[ size_t( d ) ].y ), std::max( ghi[ gi ].z, hi[ size_t( d ) ].z ) };
            }
        }
        // A box's overlap with a portal's opening, as a share of the opening (-1: not in its plane,
        // within `slack` past the box's own half-thickness across it).
        auto share = [ & ]( const Portal& p, Vec3 bl, Vec3 bh, float slack ) -> float
        {
            const Vec3 c = ( bl + bh ) * 0.5f, h = ( bh - bl ) * 0.5f;
            auto extent = [ & ]( Vec3 ax ) { return std::fabs( h.x * ax.x ) + std::fabs( h.y * ax.y ) + std::fabs( h.z * ax.z ); };
            const Vec3 rel = c - p.center;
            if ( std::fabs( Dot( rel, p.normal ) ) > extent( p.normal ) + slack ) return -1.0f;
            const float halfW = p.width * 0.5f, halfH = p.height * 0.5f;
            const float cu = Dot( rel, p.axisU ), cv = Dot( rel, p.axisV ), eu = extent( p.axisU ), ev = extent( p.axisV );
            const float ou = std::min( halfW, cu + eu ) - std::max( -halfW, cu - eu );
            const float ov = std::min( halfH, cv + ev ) - std::max( -halfH, cv - ev );
            if ( ou <= 0.0f || ov <= 0.0f ) return -1.0f;
            return std::min( 1.0f, ( ou * ov ) / ( p.width * p.height ) );
        };

        std::vector<uint8_t> linked( doors.size(), 0 ), groupLinked( groups.size(), 0 );
        std::vector<std::vector<std::pair<float, int>>> cover( portals.size() );   // per portal: (share, leaf)
        // The leaf must lie in the opening's plane: within a voxel first; a door linked nowhere then
        // gets two (the patch can sit up to two voxels off the door: r11 3.7, big_doors 3.2 cause 2).
        for ( int pass = 0; pass < 2; pass++ )
        {
            // Ultra's 8-unit cubes: at least 32 units, a doorway's depth (beta9; toska's elevators, whose
            // doors slide 20 units in front of the opening's narrowest place).
            const float slack = pass == 0 ? voxel : std::max( 32.0f, 2.0f * voxel );
            for ( size_t pi = 0; pi < portals.size(); pi++ )
            {
                const Portal& p = portals[ pi ];
                if ( p.width <= 0.0f || p.height <= 0.0f ) continue;
                // A row of doors across one wide opening (beta11: a cinema's seven, 8 % of it each) counts
                // together: the doors that lie in the opening, facing it.
                std::vector<float> shares( groups.size(), -1.0f );
                std::vector<char> inRow( groups.size(), 0 );
                float row = 0.0f;
                int rowDoors = 0;
                for ( size_t gi = 0; gi < groups.size(); gi++ )
                {
                    const float s = shares[ gi ] = share( p, glo[ gi ], ghi[ gi ], slack );
                    if ( s < 0.02f ) continue;
                    // Leaf by leaf: a pane or a trim prop that touches a door doesn't turn it.
                    float facing = 0.0f;
                    for ( int d : groups[ gi ] )
                    {
                        const float sd = share( p, lo[ size_t( d ) ], hi[ size_t( d ) ], slack );
                        if ( sd < 0.02f ) continue;
                        const Vec3 e = hi[ size_t( d ) ] - lo[ size_t( d ) ];
                        int thin = 0;
                        for ( int k = 1; k < 3; k++ ) if ( Axis( e, k ) < Axis( e, thin ) ) thin = k;
                        const float face = Axis( e, ( thin + 1 ) % 3 ) * Axis( e, ( thin + 2 ) % 3 );
                        if ( std::fabs( Axis( p.normal, thin ) ) >= 0.7f && sd * p.width * p.height >= 0.6f * face ) facing += sd;
                    }
                    if ( facing <= 0.0f ) continue;
                    inRow[ gi ] = 1;
                    row += facing;
                    rowDoors++;
                }
                const bool isRow = rowDoors > 1 && row >= coverageMin;
                for ( size_t gi = 0; gi < groups.size(); gi++ )
                {
                    if ( pass == 1 && groupLinked[ gi ] ) continue;
                    // A doorway a door cut takes any leaf in it; elsewhere the door must cover enough of it.
                    if ( shares[ gi ] < ( p.doorCover > 0.0f || ( isRow && inRow[ gi ] ) ? 0.02f : coverageMin ) ) continue;
                    for ( int d : groups[ gi ] )
                    {
                        const float sd = share( p, lo[ size_t( d ) ], hi[ size_t( d ) ], slack );
                        if ( sd <= 0.0f ) continue;
                        bool already = false;
                        for ( const auto& c : cover[ pi ] ) if ( c.second == d ) already = true;
                        if ( already ) continue;
                        cover[ pi ].push_back( { sd, d } );
                        linked[ size_t( d ) ] = 1;
                        groupLinked[ gi ] = 1;
                    }
                }
            }
        }
        // A doorway made from the map's own areaportal names its door (Portal::areaportalDoors): that
        // door belongs to it even when its box sits off the patch's plane.
        for ( size_t pi = 0; pi < portals.size(); pi++ )
        {
            const Portal& p = portals[ pi ];
            if ( p.width <= 0.0f || p.height <= 0.0f ) continue;
            for ( int id : p.areaportalDoors )
                for ( size_t d = 0; d < doors.size(); d++ )
                {
                    if ( doors[ d ].entIndex != id || hi[ d ].x < lo[ d ].x ) continue;
                    bool already = false;
                    for ( const auto& c : cover[ pi ] ) if ( c.second == int( d ) ) already = true;
                    if ( already ) continue;
                    const float sd = share( p, lo[ d ], hi[ d ], 4.0f * voxel );
                    cover[ pi ].push_back( { sd > 0.0f ? sd : 1.0f, int( d ) } );
                    linked[ d ] = 1;
                }
        }
        // How much of a portal's opening its leaves cover when shut (round 12, big doors item 2): a
        // point of the opening in no leaf (grown half a voxel, as the voxels round) with air on both
        // sides is a gap; one in a wall (a jamb or lintel the measured opening took in) is no gap.
        auto airAt = [ & ]( Vec3 q )
        {
            return VoxelRegion( int( std::floor( ( q.x - origin.x ) / voxel ) ), int( std::floor( ( q.y - origin.y ) / voxel ) ), int( std::floor( ( q.z - origin.z ) / voxel ) ) ) != 0;
        };
        auto covered = [ & ]( const Portal& p, const std::vector<std::pair<float, int>>& leaves ) -> float
        {
            if ( voxel <= 0.0f || nx <= 0 ) return 1.0f;
            struct Rect { float u0, u1, v0, v1; };
            std::vector<Rect> rects;
            const float grow = 0.5f * voxel;
            for ( const auto& [ s, d ] : leaves )
            {
                const Vec3 c = ( lo[ size_t( d ) ] + hi[ size_t( d ) ] ) * 0.5f - p.center, h = ( hi[ size_t( d ) ] - lo[ size_t( d ) ] ) * 0.5f;
                auto extent = [ & ]( Vec3 ax ) { return std::fabs( h.x * ax.x ) + std::fabs( h.y * ax.y ) + std::fabs( h.z * ax.z ) + grow; };
                const float cu = Dot( c, p.axisU ), cv = Dot( c, p.axisV ), eu = extent( p.axisU ), ev = extent( p.axisV );
                rects.push_back( { cu - eu, cu + eu, cv - ev, cv + ev } );
            }
            const int nu = std::clamp( int( p.width / ( 0.5f * voxel ) ), 4, 64 ), nv = std::clamp( int( p.height / ( 0.5f * voxel ) ), 4, 64 );
            uint32_t in = 0, gap = 0;
            for ( int iu = 0; iu < nu; iu++ )
                for ( int iv = 0; iv < nv; iv++ )
                {
                    const float a = ( ( float( iu ) + 0.5f ) / float( nu ) - 0.5f ) * p.width, b = ( ( float( iv ) + 0.5f ) / float( nv ) - 0.5f ) * p.height;
                    bool inLeaf = false;
                    for ( const Rect& r : rects ) if ( a >= r.u0 && a <= r.u1 && b >= r.v0 && b <= r.v1 ) { inLeaf = true; break; }
                    if ( inLeaf ) { in++; continue; }
                    const Vec3 q = p.center + p.axisU * a + p.axisV * b;
                    if ( airAt( q + p.normal * grow ) && airAt( q - p.normal * grow ) ) gap++;
                }
            return in + gap == 0 ? 1.0f : float( in ) / float( in + gap );
        };
        for ( size_t pi = 0; pi < portals.size(); pi++ )
        {
            Portal& p = portals[ pi ];
            p.doors.clear();
            p.doorShut.clear();
            p.door = -1;
            auto& c = cover[ pi ];
            if ( c.empty() ) continue;
            // The primary is the one that covers most.
            std::sort( c.begin(), c.end(), []( const auto& a, const auto& b ) { return a.first > b.first || ( a.first == b.first && a.second < b.second ); } );
            float sum = 0.0f;
            for ( const auto& [ s, d ] : c ) sum += s;
            // How much of the opening the leaves shut together: all of it where the bake saw them
            // seal it; elsewhere what the map's air says (a hangar door under a gap: about 0.9).
            const float closed = p.doorCover >= 0.999f ? 1.0f : covered( p, c );
            for ( const auto& [ s, d ] : c )
            {
                p.doors.push_back( d );
                p.doorShut.push_back( closed * s / std::max( 1e-6f, sum ) );
            }
            p.door = p.doors.front();
        }
        stats.doorsLinked = stats.doorsUnlinked = stats.doorsInRoom = stats.doorsOther = 0;
        for ( DoorUse u : DoorUses() )
            ( u == DoorUse::Linked ? stats.doorsLinked : u == DoorUse::Missed ? stats.doorsUnlinked : u == DoorUse::InRoom ? stats.doorsInRoom : stats.doorsOther )++;
    }

    std::vector<SoundMap::DoorUse> SoundMap::DoorUses() const
    {
        std::vector<DoorUse> use( doors.size(), DoorUse::Other );
        for ( const Portal& p : portals )
            for ( int d : p.doors ) if ( d >= 0 && size_t( d ) < use.size() ) use[ size_t( d ) ] = DoorUse::Linked;
        const std::vector<int> axes = DoorLeafAxes( doors );
        for ( size_t d = 0; d < doors.size(); d++ )
        {
            if ( use[ d ] == DoorUse::Linked || axes[ d ] < 0 ) continue;
            // The rooms on its two sides, a step off its faces.
            const Vec3 mid = ( doors[ d ].mins + doors[ d ].maxs ) * 0.5f;
            Vec3 step{};
            SetAxis( step, axes[ d ], 0.5f * Axis( doors[ d ].maxs - doors[ d ].mins, axes[ d ] ) + std::max( 16.0f, voxel ) );
            const int a = RegionAt( mid - step ), b = RegionAt( mid + step );
            use[ d ] = a >= 0 && b >= 0 && a != b ? DoorUse::Missed : ( a >= 0 || b >= 0 ? DoorUse::InRoom : DoorUse::Other );
        }
        return use;
    }
}
