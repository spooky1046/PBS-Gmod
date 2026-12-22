#pragma once

// Ultra: adaptive cube sizes (PBS 2, round 13; reports/raw/r13/ultra_design.md).
//
// 93-99.6 % of a map's air is open sky (baking.md 4.3), so a uniform fine bake spends nearly all its
// cubes where they matter least, and on a big map the air budget forces coarse cubes everywhere
// (gm_boreas at Accurate: 36-unit cubes). Ultra bakes the map twice with the same bake (bake.cpp):
//
//  1 a coarse pass over the whole map at Accurate's cube size for it (16, coarser where the air budget
//    needs it): Ultra's open air is never coarser than Accurate's;
//  2 zones: its covered air (a solid above it: buildings, hangars, tunnels, porches) grown by a
//    margin (zoneMarginUnits), so a zone holds the rooms, their walls, doorways and vents, and the
//    street just outside, and its border lies in the open air. When the zones don't fit at the size
//    wanted, their giant parts (CoveredPart: the air under a map's terrain or ground) stay coarse;
//  3 a fine pass (C / k: 12 or so, 8 or so where cheap) on a grid aligned with the coarse one, flooding
//    only the zones (and, outside them, air under a roof that the coarse pass didn't find: a wing
//    behind a doorway or vent the coarse cubes closed); elsewhere a cube counts as open sky;
//  4 the stitch: a fine room touching coarse air across the zone border joins that coarse room when
//    both are indoors or both outdoors (no doorway in the open air); indoors against outdoors makes
//    a seam portal. Coarse rooms the zones swallowed whole are dropped, coarse portals inside the
//    zones too (the fine pass has them); an opening the border cut into pieces is one portal again.
//    The grid keeps the fine cubes in the zones and the coarse grid behind them
//    (SoundMap::coarseScale): every VoxelRegion caller is unchanged.
//
// Then ray reverb on the stitched map and the doors linked, as in a plain bake.

#include "bake.h"

#include <array>
#include <bitset>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace pbs::soundmap
{
    // A set of cells (bits, row by row in x), on a grid of cells `scale` cubes wide. Sparse (round 14):
    // a tile is one word of a row (64 cells in x) for 8 rows in y and 8 in z (512 bytes), made on the
    // first Set in it. As one dense bitset over gm_construct's coarse grid a mask took 490 MB whatever
    // it held, and Ultra kept five alive in its fine pass (4.9 GB peak); its zones fill a few MB of tiles.
    struct ZoneMask
    {
        static constexpr size_t kTileWords = 64;    // 8 rows in y by 8 in z
        int scale = 1;
        int nx = 0, ny = 0, nz = 0;                 // cells
        int words = 0;                              // per row
        int ty = 0, tz = 0;                         // tiles in y and in z
        std::vector<int32_t> tiles;                 // per tile (x fastest): its place in `blocks` / kTileWords (-1: none, all clear)
        std::vector<uint64_t> blocks;               // the made tiles' words

        void Allocate( int cellScale, int sizeX, int sizeY, int sizeZ );
        bool Allocated() const { return !tiles.empty(); }
        size_t TileOf( int w, int y, int z ) const { return size_t( w ) + size_t( words ) * ( size_t( y >> 3 ) + size_t( ty ) * size_t( z >> 3 ) ); }
        static size_t InTile( int y, int z ) { return size_t( ( z & 7 ) * 8 + ( y & 7 ) ); }
        // The word of row (y, z) with cells 64 w .. 64 w + 63 (all clear where no tile is made).
        uint64_t Word( int w, int y, int z ) const
        {
            const int32_t t = tiles[ TileOf( w, y, z ) ];
            return t < 0 ? 0 : blocks[ size_t( t ) * kTileWords + InTile( y, z ) ];
        }
        uint64_t& WordRef( int w, int y, int z );   // makes its tile
        bool Cell( int cx, int cy, int cz ) const
        {
            if ( cx < 0 || cy < 0 || cz < 0 || cx >= nx || cy >= ny || cz >= nz ) return false;
            return ( ( Word( cx >> 6, cy, cz ) >> ( cx & 63 ) ) & 1 ) != 0;
        }
        void Set( int cx, int cy, int cz )
        {
            if ( cx < 0 || cy < 0 || cz < 0 || cx >= nx || cy >= ny || cz >= nz ) return;
            WordRef( cx >> 6, cy, cz ) |= uint64_t( 1 ) << ( cx & 63 );
        }
        void Clear( int cx, int cy, int cz )
        {
            if ( cx < 0 || cy < 0 || cz < 0 || cx >= nx || cy >= ny || cz >= nz ) return;
            const int32_t t = tiles[ TileOf( cx >> 6, cy, cz ) ];
            if ( t >= 0 ) blocks[ size_t( t ) * kTileWords + InTile( cy, cz ) ] &= ~( uint64_t( 1 ) << ( cx & 63 ) );
        }
        // A cube of the fine grid (`scale` cubes to a cell).
        bool Fine( int x, int y, int z ) const { return x >= 0 && y >= 0 && z >= 0 && Cell( x / scale, y / scale, z / scale ); }
        // Grows the set by `cells` in every direction (a box: Chebyshev distance).
        void Dilate( int cells );
        void Add( const ZoneMask& other );          // ... and other's cells (the same grid)
        void Remove( const ZoneMask& other );       // ... less other's cells (the same grid)
        // Each cell of the set, tile by tile.
        template <typename F> void ForEachCell( F&& f ) const
        {
            for ( size_t i = 0; i < tiles.size(); i++ )
            {
                if ( tiles[ i ] < 0 ) continue;
                const int w = int( i % size_t( words ) ), y0 = int( ( i / size_t( words ) ) % size_t( ty ) ) * 8, z0 = int( i / ( size_t( words ) * size_t( ty ) ) ) * 8;
                const uint64_t* tile = blocks.data() + size_t( tiles[ i ] ) * kTileWords;
                for ( size_t k = 0; k < kTileWords; k++ )
                    for ( uint64_t word = tile[ k ]; word; word &= word - 1 )
                        f( w * 64 + int( std::bitset<64>( ( word & ( ~word + 1 ) ) - 1 ).count() ), y0 + int( k & 7 ), z0 + int( k >> 3 ) );
            }
        }
        uint64_t Count() const;
        bool Empty() const;
        uint64_t MemoryBytes() const { return uint64_t( tiles.capacity() ) * sizeof( int32_t ) + uint64_t( blocks.capacity() ) * sizeof( uint64_t ); }
    };

    // One pass of the bake with Ultra's options (bake.cpp; a plain bake passes none).
    struct BakePassOptions
    {
        // The grid: this origin and size in cubes instead of the map's bounds (the fine pass shares
        // the coarse pass's origin, with k times its cells).
        bool fixedGrid = false;
        Vec3 origin;
        int nx = 0, ny = 0, nz = 0;
        // Fine pass: air is flooded only in `zone` (scale: fine cubes per cell), or outside it under a
        // roof (a brush, not terrain; one ray up per cell, cached) where the coarse pass found no air (coarseAir, same
        // cells: a wing behind a doorway the coarse cubes closed), at most extendMax cubes of that;
        // elsewhere a cube counts as open sky. zoneSeeds: cubes flooded first, exactly as given (no
        // search round them).
        const ZoneMask* zone = nullptr;
        const ZoneMask* coarseAir = nullptr;
        std::vector<std::array<int, 3>> zoneSeeds;
        uint64_t extendMax = 0;
        // Coarse pass: its covered air cubes (a solid above them in their column, step 1b), set in a
        // mask of this pass's own cubes (scale 1).
        ZoneMask* covered = nullptr;
        bool rays = true;                           // step 7b (ray reverb)
        bool doors = true;                          // step 8 (LinkDoors)
        // Filled by the pass: fine cubes flooded outside the zone (under a roof).
        uint64_t* extended = nullptr;
    };

    bool BakePass( const BakeInput& in, float voxel, const BakePassOptions& options, SoundMap& out, std::string& error );

    // Ultra: the whole bake (Bake calls it when in.settings.adaptive).
    bool BakeAdaptive( const BakeInput& in, SoundMap& out, std::string& error );

    // Steps 2-7 above with the sizes picked: `coarse` units in the open air, about `fineWanted` in the
    // zones, whose pass may take fineBudget air cubes. zoned: whether the zones were made (without
    // them, `out` is the coarse pass).
    struct ZonePlan
    {
        float coarse = 0.0f, fineWanted = 12.0f;
        uint64_t fineBudget = 0;
        bool finest = true;                         // 8 units or so where that is cheap (Ultra)
        double countSeconds = 0.0;                  // what picking them took
    };
    bool BakeZones( const BakeInput& in, const ZonePlan& plan, SoundMap& out, std::string& error, bool& zoned );

    // Fast, Normal and Accurate on a map too big for their cube size (beta12): `voxel` is what the whole
    // map would get (PickBakeVoxel). The same number of cubes, but small ones where it matters: the zones
    // at the size asked or finer, the open air a little coarser than `voxel`, at most twice the size
    // asked. False: the map is all building, or has none (it bakes at `voxel`).
    constexpr float kZonesAbove = 1.1f;             // times the size asked: closer than that, it isn't worth two passes
    bool PlanZones( const BakeInput& in, float voxel, ZonePlan& plan );

    // The cube sizes Ultra picks (also for the estimates: bake.cpp EstimateAir, cl_soundmap.lua
    // UltraSizes). The open air: Accurate's size for the map (bake.h PickBakeVoxel with
    // settings.accurateVoxel and the same budget), so Ultra's open air is never coarser than Accurate's,
    // and its pass costs what Accurate's bake does (each pass within the budget: the memory; together at
    // most about twice Accurate's air: the time, 4-5 minutes at the most). The zones: a whole number of
    // cubes to an open-air one (2-16), at least 8 units.
    struct AdaptiveSizes
    {
        float coarse = 36.0f, fine = 12.0f;
        int scale = 3;                              // coarse / fine (0: no fine size fits a cube that small)
    };
    // Accurate's size from one count of the air (the estimate's way; the bake counts it again): `asked`,
    // or where its air (airAtAsked) passes 0.9 of the budget, the size at which it fits, up to maxVoxel.
    float OpenAirVoxel( float asked, uint64_t budget, double airAtAsked, float maxVoxel = 64.0f );
    // The zones' size at `coarse`: the finest, when it is 8 or so (at most kCheapFineMax) and its air takes
    // at most kCheapShare of the budget; else
    // the coarsest at most 10 % past fineWanted (WantedScale), or the next coarser ones, the first within
    // kFineShare of it; failing all, the coarsest (scale 2). zoneCoarseAir: the zones' air cubes at `coarse` units.
    // finest: false leaves out the first of these.
    AdaptiveSizes PickFineVoxel( float coarse, float fineWanted, uint64_t budget, double zoneCoarseAir, bool finest = true );
    int FinestScale( float coarse );                // the most fine cubes to a coarse one: at least 8 units, at most 16 (< 2: none)
    int WantedScale( float coarse, float fineWanted );
    bool NextFine( float coarse, AdaptiveSizes& sizes );   // the next coarser fine size (false: none)
    constexpr double kFineShare = 0.9;              // of the budget, for the zones
    constexpr double kCheapShare = 0.35;            // ... for the finest size
    constexpr float kCheapFineMax = 8.8f;           // ... when it is about 8 units
    constexpr float kUltraFineVoxel = 12.0f;        // Ultra's zones asked (cl_soundmap.lua LEVELS[ 3 ]), for the estimate
    // Fine cubes per coarse cube of zone air (the fine flood also opens what the coarse cubes closed,
    // and air under roofs beyond the zones): measured on test scenes and four maps (round 13).
    constexpr double kZoneFineSlack = 1.15;

    // The covered air in parts (6-connected cells of a mask), largest first: each one's cells and one
    // of them. A part that alone would take over a quarter of the zones' budget at a fine size is a
    // giant (the air under a map's terrain or ground, gm_boreas and rp_southside: 8-18 M cubes at 48
    // units): when the zones don't fit at that size, giants stay coarse and the rest is fine.
    struct CoveredPart
    {
        uint64_t cells = 0;
        int x = 0, y = 0, z = 0;
    };
    std::vector<CoveredPart> CoveredParts( const ZoneMask& covered );
    void ClearPart( ZoneMask& mask, const CoveredPart& part );   // the part's cells (6-connected from its cell)
    // The parts' share of the zones' air that is giant at `fine` units: `zoneAir` air cubes of the zones
    // at `cell` units over `coveredCells` covered ones; true when dropping them makes the rest fit.
    // dropped: true for each giant part (same order as parts).
    bool DropGiants( const std::vector<CoveredPart>& parts, uint64_t coveredCells, double zoneAir, float cell, float fine, uint64_t budget,
                     std::vector<char>& dropped, double& restAir );
    // The zones' size, giants and all (the bake and the estimate): PickFineVoxel, and when that is
    // coarser than WantedScale or doesn't fit, the finest from WantedScale on at which the zones fit
    // whole or without their giant parts. zoneAir: the zones' air cubes at `cell` units; parts: the
    // covered parts (asked for only then); dropped: per part, empty when none stays coarse.
    AdaptiveSizes PickZoneSizes( float coarse, float fineWanted, uint64_t budget, double zoneAir, float cell, uint64_t coveredCells,
                                 const std::function<const std::vector<CoveredPart>&()>& parts, std::vector<char>& dropped, bool finest = true );

    // The zones of a quick count (bake.cpp EstimateAir), in its cells of `cell` units.
    struct ZoneCount
    {
        float cell = 0.0f;
        double air = 0.0, zoneAir = 0.0;            // air cells: all, and in the zones
        uint64_t coveredCells = 0;
        std::vector<CoveredPart> parts;
    };
}
