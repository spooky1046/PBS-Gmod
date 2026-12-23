#pragma once

// The map as sound sees it (plan A14), built from the BSP:
//  - convex solids (brushes, prop collision hulls) for wall thickness, with a BVH;
//  - a triangle mesh of everything that blocks, for Steam Audio's ray tracing;
//  - displacements (terrain) as open surfaces;
//  - brush entity models that move (doors, trains, breakables) in their own space.
//
// Everything here is in Source units and Source axes. coords.h converts to Steam Audio's
// space when the scene is created. Built once per map on a worker thread, then read-only
// (queries are safe from any thread).

#include "bsp.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace pbs::geo
{
    enum class SolidKind : uint8_t
    {
        Block,   // CONTENTS_SOLID / CONTENTS_WINDOW, props
        Grate,   // CONTENTS_GRATE: mostly open
        Water,   // a separate medium, not an obstacle
    };

    // Rotation (columns: forward, left, up, as Source's AngleMatrix) and origin.
    struct Transform
    {
        float m[ 3 ][ 3 ] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 } };
        Vec3 origin;

        Vec3 Rotate( Vec3 v ) const;
        Vec3 RotateInverse( Vec3 v ) const;
        Vec3 Apply( Vec3 p ) const { return Rotate( p ) + origin; }
        Vec3 ApplyInverse( Vec3 p ) const { return RotateInverse( p - origin ); }
        static Transform FromAngles( Vec3 origin, Vec3 anglesDegrees );
    };

    struct ConvexSolid
    {
        std::vector<Plane> planes;   // inside where dot(normal, p) <= dist for every plane
        Vec3 mins, maxs;
        int surface = -1;            // index into World::surfaces
        SolidKind kind = SolidKind::Block;
        int brush = -1;              // BSP brush it came from (-1 for props), for diagnosis
        uint32_t contents = 0;
        // Part of a map prop no larger than a car: sound goes round it as round one a player put there
        // (ThingLossDb), not as round a building.
        bool thing = false;
    };

    struct TriangleMesh
    {
        std::vector<Vec3> vertices;
        std::vector<std::array<int32_t, 3>> triangles;
        std::vector<int32_t> surfaces;   // per triangle

        void AddPolygon( const std::vector<Vec3>& polygon, int surface );   // convex, fan-triangulated
        void Append( const TriangleMesh& other, const Transform* transform );
        void Bounds( Vec3& mins, Vec3& maxs ) const;
    };

    // Does a + d * t meet the box for a t in 0..most?
    inline bool SegmentHitsBox( Vec3 a, Vec3 d, Vec3 mins, Vec3 maxs, float most = 1.0f )
    {
        float t0 = 0.0f, t1 = most;
        const float o[ 3 ] = { a.x, a.y, a.z }, dir[ 3 ] = { d.x, d.y, d.z };
        const float lo[ 3 ] = { mins.x, mins.y, mins.z }, hi[ 3 ] = { maxs.x, maxs.y, maxs.z };
        for ( int i = 0; i < 3; i++ )
        {
            if ( std::fabs( dir[ i ] ) < 1e-12f )
            {
                if ( o[ i ] < lo[ i ] || o[ i ] > hi[ i ] ) return false;
                continue;
            }
            const float inv = 1.0f / dir[ i ];
            float ta = ( lo[ i ] - o[ i ] ) * inv, tb = ( hi[ i ] - o[ i ] ) * inv;
            if ( ta > tb ) std::swap( ta, tb );
            t0 = std::max( t0, ta );
            t1 = std::min( t1, tb );
            if ( t0 > t1 ) return false;
        }
        return true;
    }

    // Bounding volume hierarchy over boxes; Query visits every item whose box the segment touches.
    class Bvh
    {
    public:
        void Build( const std::vector<Vec3>& mins, const std::vector<Vec3>& maxs );
        void Query( Vec3 a, Vec3 b, const std::function<void( int )>& visit ) const;
        // The same until `visit` answers true (then so does this). `most`: how far along the segment
        // still matters; `visit` may bring it nearer (the nearest hit so far).
        template <class F> bool Each( Vec3 a, Vec3 b, const float& most, F&& visit ) const
        {
            if ( m_nodes.empty() ) return false;
            const Vec3 d = b - a;
            int stack[ 128 ];
            int top = 0;
            stack[ top++ ] = 0;
            while ( top > 0 )
            {
                const Node& n = m_nodes[ size_t( stack[ --top ] ) ];
                if ( !SegmentHitsBox( a, d, n.mins, n.maxs, most ) ) continue;
                if ( n.left < 0 )
                {
                    for ( int i = n.first; i < n.first + n.count; i++ )
                        if ( visit( m_items[ size_t( i ) ] ) ) return true;
                    continue;
                }
                if ( top + 2 <= 128 )
                {
                    stack[ top++ ] = n.left;
                    stack[ top++ ] = n.right;
                }
            }
            return false;
        }
        // Items whose node boxes overlap [lo, hi] (the caller checks the items' own bounds).
        void QueryBox( Vec3 lo, Vec3 hi, const std::function<void( int )>& visit ) const;
        bool Empty() const { return m_nodes.empty(); }

    private:
        struct Node { Vec3 mins, maxs; int left = -1, right = -1, first = 0, count = 0; };
        int BuildNode( std::vector<int>& items, int first, int count, const std::vector<Vec3>& mins, const std::vector<Vec3>& maxs );
        std::vector<Node> m_nodes;
        std::vector<int> m_items;
    };

    // Where a segment from a to b runs inside a convex solid: [enter, exit] as fractions 0..1.
    bool ClipSegment( const ConvexSolid& solid, Vec3 a, Vec3 b, float& enter, float& exit );
    bool PointInside( const ConvexSolid& solid, Vec3 p, float epsilon = 0.0f );
    // How squarely a->b goes through the solid between those fractions: 1 straight through its faces,
    // less the more slanted (the path in it times this is the wall's thickness). The same from b to a.
    float Squareness( const ConvexSolid& solid, Vec3 a, Vec3 b, float enter, float exit );

    // Builds a convex solid from a triangle soup (a physics hull), planes facing outwards.
    bool SolidFromHull( const std::vector<Vec3>& triangleSoup, int surface, ConvexSolid& out );

    // Geometry of one brush model in its own space (a door, train, breakable).
    struct ModelGeometry
    {
        std::vector<ConvexSolid> solids;
        TriangleMesh mesh;
        Bvh bvh;
    };

    // Collision hulls of a static prop model, supplied by the Lua side.
    struct PropModel
    {
        std::vector<std::vector<Vec3>> hulls;   // triangle soups in model space
        std::string surface;                    // the model's surfaceprop
    };

    struct BuildStats
    {
        int brushesBlock = 0, brushesGrate = 0, brushesWater = 0, brushesSkipped = 0;
        int displacements = 0, staticEntities = 0, dynamicModels = 0;
        int propsPlaced = 0, propsSkipped = 0, propsMissing = 0;
        int triangles = 0;
    };

    // The map's own inside and outside (its BSP tree, beta9): a leaf is solid inside a structural
    // brush and in the emptiness round the map, where no one can be. children: another node, or
    // kOpenLeaf / kSolidLeaf.
    struct TreeNode
    {
        static constexpr int32_t kOpenLeaf = -1, kSolidLeaf = -2;
        Plane plane;                                     // children[ 0 ] on its front
        int32_t children[ 2 ] = { kOpenLeaf, kOpenLeaf };
    };

    struct World
    {
        // Surface names: texture names of brush sides, then "prop:<surfaceprop>". Each maps
        // to an acoustic material on the Lua side.
        std::vector<std::string> surfaces;
        std::unordered_map<std::string, int> surfaceIndex;
        std::vector<int> surfaceMaterial;            // filled in later (material table index)

        std::vector<ConvexSolid> solids;             // static, world space
        Bvh solidBvh;
        TriangleMesh mesh;                           // static blocking triangles (Steam Audio)
        TriangleMesh terrain;                        // displacements (also in mesh)
        Bvh terrainBvh;
        std::vector<ModelGeometry> models;           // index = BSP model; dynamic brush models only
        std::vector<int> dynamicModelIndices;
        std::vector<TreeNode> tree;                  // world model; empty: not known
        Vec3 mins, maxs;                             // world model bounds
        BuildStats stats;

        int SurfaceId( const std::string& name );

        // Every solid the segment passes through: visit(solid, enterFraction, exitFraction).
        void TraceSolids( Vec3 a, Vec3 b, const std::function<void( const ConvexSolid&, float, float )>& visit ) const;
        // Every terrain triangle the segment crosses: visit(triangle, fraction).
        void TraceTerrain( Vec3 a, Vec3 b, const std::function<void( int, float )>& visit ) const;
        // First blocking hit along a->b (solids and terrain), as a fraction; 1 when clear.
        // solid: index of the solid hit, or -1 (terrain or nothing).
        // ground: index of the terrain triangle hit, or -1.
        float FirstHit( Vec3 a, Vec3 b, int* solid = nullptr, int* ground = nullptr ) const;
        // Does anything block a->b before that fraction of it? Stops at the first (sight lines).
        bool Blocked( Vec3 a, Vec3 b, float before ) const;
        // Terrain is an open surface with no inside: the fraction at which a->b comes out of it from
        // below, when that is the first thing it meets; else -1.
        float OutOfGround( Vec3 a, Vec3 b ) const;
        // margin: how far out of a solid still counts as inside (negative: how deep in it must be).
        bool InsideBlockingSolid( Vec3 p, float margin = -0.1f ) const;
        bool InWater( Vec3 p ) const;   // inside a water (or slime) brush
        // The tree under a box: the last node that holds all of it (to start InSolidLeaf from, for
        // points in the box), or a leaf when the box lies in one.
        int32_t TreeUnder( Vec3 lo, Vec3 hi ) const;
        // In a solid leaf of the tree: in a wall of the map, or outside it.
        bool InSolidLeaf( Vec3 p, int32_t from = 0 ) const;
    };

    struct BuildInput
    {
        const Bsp* bsp = nullptr;
        std::unordered_map<std::string, PropModel> propModels;   // by model name, from Lua
        const std::atomic<bool>* cancel = nullptr;
        std::function<void( float )> progress;                   // 0..1
    };

    bool BuildWorld( const BuildInput& input, World& out, std::string& error );

    // Brush entity classes that move or disappear, and those that are static walls.
    bool IsDynamicBrushClass( const std::string& classname );
    bool IsStaticBrushClass( const std::string& classname );
}
