// Lua bindings for the sound map (PBS 2): bake it on a low-priority worker, save and load it
// (data/pbs/soundmaps/<map>.dat, checked against the map), and query rooms and portals.
//
//   pbs.SoundMapBake( { voxel = 24, seeds = { x, y, z, ... }, people = { x, y, z, ... }, doors = { { id, class, x0, y0, z0, x1, y1, z1 }, ... } } ) -> ok, error
//   pbs.SoundMapStatus() -> phase ("none", "baking", "ready", "failed", "cancelled"), progress 0..1, step, error
//   pbs.SoundMapCancel()
//   pbs.SoundMapLoad( { doors = { ... } }? ) -> ok, error   (the saved bake of the current map; doors linked now)
//   pbs.SoundMapInfo() -> { regions, spaces, portals, doors, doorsLinked, doorsUnlinked, voxel, airVoxels, seconds, bytes, phaseSeconds = {...} } | nil
//   pbs.SoundMapRegions() -> { { mins = {3}, maxs = {3}, centroid = {3}, volume, rt60 = {3}, outdoor, sky, peak, space, portals = {...} }, ... }
//   pbs.SoundMapPortals() -> { { a, b, center = {3}, normal = {3}, u = {3}, v = {3}, width, height, area, door, leaves, joint }, ... }
//   pbs.SoundMapRegionAt( x, y, z ) -> region (1-based) | nil
//   pbs.SoundMapClear()

#include "soundmap_bindings.h"

#include "cache/cache_file.h"
#include "soundmap/bake.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

using namespace GarrysMod::Lua;

namespace pbs
{
    namespace
    {
        constexpr uint32_t kBakeVersion = 4;   // bake settings and algorithm; bump to re-bake old maps (3: doors by map creation ID; 4: hallways as one space, skybox flood)

        struct SoundMapState
        {
            std::thread thread;
            std::atomic<bool> cancel{ false };
            std::atomic<float> progress{ 0.0f };
            std::atomic<int> phase{ 0 };   // 0 none, 1 baking, 2 ready, 3 failed, 4 cancelled
            std::mutex mutex;              // map, step, error
            std::shared_ptr<const soundmap::SoundMap> map;
            std::string step, error;
        };
        SoundMapState g_sm;
        const char* const kPhase[] = { "none", "baking", "ready", "failed", "cancelled" };

        SoundMapSource g_source;

        void Join()
        {
            g_sm.cancel = true;
            if ( g_sm.thread.joinable() ) g_sm.thread.join();
            g_sm.cancel = false;
        }

        std::wstring FilePath()
        {
            if ( !g_source.dataFolder || !g_source.mapName ) return L"";
            const std::string name = g_source.mapName();
            return g_source.dataFolder( "soundmaps" ) + std::wstring( name.begin(), name.end() ) + L".dat";
        }

        cache::Key KeyFor( const geo::World& world )
        {
            cache::Key k;
            k.kind = "soundmap";
            k.mapChecksum = g_source.checksum ? g_source.checksum( world ) : 0;
            k.settingsVersion = kBakeVersion;
            return k;
        }

        void PushVec( ILuaBase* LUA, Vec3 v )
        {
            LUA->CreateTable();
            LUA->PushNumber( v.x ); LUA->SetField( -2, "x" );
            LUA->PushNumber( v.y ); LUA->SetField( -2, "y" );
            LUA->PushNumber( v.z ); LUA->SetField( -2, "z" );
        }

        float FieldNumber( ILuaBase* LUA, int table, const char* key, float fallback )
        {
            LUA->GetField( table, key );
            const float v = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : fallback;
            LUA->Pop();
            return v;
        }

        // The `doors` field of a table at `table`: { { id, class, x0, y0, z0, x1, y1, z1 }, ... }, the
        // boxes in each door's closed pose (sv_doors.lua). Malformed entries are skipped.
        std::vector<soundmap::Door> ReadDoors( ILuaBase* LUA, int table )
        {
            std::vector<soundmap::Door> doors;
            LUA->GetField( table, "doors" );
            if ( LUA->IsType( -1, Type::Table ) )
            {
                const int n = std::min( int( LUA->ObjLen( -1 ) ), 100000 );
                for ( int i = 1; i <= n; i++ )
                {
                    LUA->PushNumber( double( i ) );
                    LUA->GetTable( -2 );
                    if ( LUA->IsType( -1, Type::Table ) )
                    {
                        soundmap::Door d;
                        float v[ 8 ] = {};
                        bool ok = true;
                        for ( int k = 0; k < 8; k++ )
                        {
                            LUA->PushNumber( double( k + 1 ) );
                            LUA->GetTable( -2 );
                            if ( k == 1 ) { if ( LUA->IsType( -1, Type::String ) ) d.classname = LUA->GetString( -1 ); }
                            else if ( LUA->IsType( -1, Type::Number ) ) v[ k ] = float( LUA->GetNumber( -1 ) );
                            else ok = false;
                            LUA->Pop();
                        }
                        d.entIndex = int( v[ 0 ] );
                        d.mins = { std::min( v[ 2 ], v[ 5 ] ), std::min( v[ 3 ], v[ 6 ] ), std::min( v[ 4 ], v[ 7 ] ) };
                        d.maxs = { std::max( v[ 2 ], v[ 5 ] ), std::max( v[ 3 ], v[ 6 ] ), std::max( v[ 4 ], v[ 7 ] ) };
                        if ( ok ) doors.push_back( d );
                    }
                    LUA->Pop();
                }
            }
            LUA->Pop();
            return doors;
        }

        std::shared_ptr<const soundmap::SoundMap> Current()
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            return g_sm.map;
        }

        // The engine gets the map on the game thread, the next time Lua looks at it after a bake
        // finished (the bake's own thread may not talk to the engine).
        std::weak_ptr<const soundmap::SoundMap> g_handed;
        bool g_handedAny = false;
        void Sync()
        {
            const auto map = Current();
            if ( g_handedAny && g_handed.lock() == map ) return;
            g_handed = map;
            g_handedAny = true;
            if ( g_source.onChange ) g_source.onChange( map );
        }

        LUA_FUNCTION( SoundMapBake )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            if ( g_sm.phase == 1 ) { LUA->PushBool( false ); LUA->PushString( "already baking" ); return 2; }
            Join();

            auto input = std::make_shared<soundmap::BakeInput>();
            input->materials = g_source.materials ? g_source.materials() : std::vector<AcousticMaterial>{};
            if ( LUA->IsType( 1, Type::Table ) )
            {
                input->settings.voxel = std::clamp( FieldNumber( LUA, 1, "voxel", input->settings.voxel ), 8.0f, 64.0f );
                input->settings.capHeight = std::clamp( FieldNumber( LUA, 1, "cap", input->settings.capHeight ), 128.0f, 4096.0f );
                // { x, y, z, x, y, z, ... } fields: seeds, and people (players: where people are).
                auto points = [ & ]( const char* field, std::vector<Vec3>& out )
                {
                    LUA->GetField( 1, field );
                    if ( LUA->IsType( -1, Type::Table ) )
                    {
                        const int n = int( LUA->ObjLen( -1 ) );
                        for ( int i = 1; i + 2 <= n; i += 3 )
                        {
                            float c[ 3 ];
                            for ( int k = 0; k < 3; k++ )
                            {
                                LUA->PushNumber( double( i + k ) );
                                LUA->GetTable( -2 );
                                c[ k ] = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : 0.0f;
                                LUA->Pop();
                            }
                            out.push_back( { c[ 0 ], c[ 1 ], c[ 2 ] } );
                        }
                    }
                    LUA->Pop();
                };
                points( "seeds", input->seeds );
                points( "people", input->people );
                input->doors = ReadDoors( LUA, 1 );
            }
            if ( g_source.mapSeeds )
                for ( const Vec3& seed : g_source.mapSeeds() ) input->seeds.push_back( seed );
            if ( g_source.skyCameras ) input->skyCameras = g_source.skyCameras();
            if ( input->seeds.empty() ) { LUA->PushBool( false ); LUA->PushString( "no seeds" ); return 2; }

            const std::wstring path = FilePath();
            const cache::Key key = KeyFor( *world );
            g_sm.progress = 0.0f;
            g_sm.phase = 1;
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.step = "starting";
                g_sm.error.clear();
            }
            g_sm.thread = std::thread( [ input, world, path, key ]()
            {
                // Below the game's threads: a bake must never make it stutter. Background mode also
                // lowers its memory and disk priority, and as an "efficiency" thread (EcoQoS) Windows 11
                // runs it on the efficiency cores of a hybrid CPU, away from the game's. Measured on
                // Fazbear's Forgotten with only the lowest priority: 31 ms a frame before, 39 during.
                SetThreadPriority( GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN );
                SetThreadPriority( GetCurrentThread(), THREAD_PRIORITY_LOWEST );
                THREAD_POWER_THROTTLING_STATE eco{};
                eco.Version = THREAD_POWER_THROTTLING_CURRENT_VERSION;
                eco.ControlMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                eco.StateMask = THREAD_POWER_THROTTLING_EXECUTION_SPEED;
                SetThreadInformation( GetCurrentThread(), ThreadPowerThrottling, &eco, sizeof( eco ) );
                input->world = world.get();
                input->cancel = &g_sm.cancel;
                input->progress = []( const char* step, float p )
                {
                    g_sm.progress = p;
                    std::lock_guard<std::mutex> lock( g_sm.mutex );
                    g_sm.step = step;
                };
                auto map = std::make_shared<soundmap::SoundMap>();
                std::string error;
                if ( !soundmap::Bake( *input, *map, error ) )
                {
                    std::lock_guard<std::mutex> lock( g_sm.mutex );
                    g_sm.error = error;
                    g_sm.phase = g_sm.cancel ? 4 : 3;
                    return;
                }
                map->mapChecksum = key.mapChecksum;
                std::vector<uint8_t> payload;
                map->Serialize( payload );
                std::string writeError;
                if ( !path.empty() && !cache::Write( path, key, payload, writeError ) )
                {
                    std::lock_guard<std::mutex> lock( g_sm.mutex );
                    g_sm.error = "baked, but not saved: " + writeError;
                }
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.map = map;
                g_sm.step = "done";
                g_sm.phase = 2;
            } );
            LUA->PushBool( true );
            return 1;
        }

        LUA_FUNCTION( SoundMapStatus )
        {
            Sync();
            LUA->PushString( kPhase[ std::clamp( g_sm.phase.load(), 0, 4 ) ] );
            LUA->PushNumber( g_sm.progress.load() );
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            LUA->PushString( g_sm.step.c_str() );
            LUA->PushString( g_sm.error.c_str() );
            return 4;
        }

        LUA_FUNCTION( SoundMapCancel )
        {
            (void)LUA;
            if ( g_sm.phase == 1 ) Join();
            return 0;
        }

        LUA_FUNCTION( SoundMapLoad )
        {
            std::shared_ptr<const geo::World> world = g_source.world ? g_source.world() : nullptr;
            if ( !world ) { LUA->PushBool( false ); LUA->PushString( "the map isn't processed yet" ); return 2; }
            if ( g_sm.phase == 1 ) { LUA->PushBool( false ); LUA->PushString( "baking" ); return 2; }
            std::vector<uint8_t> payload;
            std::string error;
            if ( !cache::Read( FilePath(), KeyFor( *world ), payload, error ) ) { LUA->PushBool( false ); LUA->PushString( error.c_str() ); return 2; }
            auto map = std::make_shared<soundmap::SoundMap>();
            if ( !map->Deserialize( payload, error ) ) { LUA->PushBool( false ); LUA->PushString( error.c_str() ); return 2; }
            // Doors are linked now, with the doors as the server lists them this session (closed
            // pose), not as they were at bake time: a door that spawned open, or a changed door,
            // never needs a new bake (round 11, A6). Without a list, the bake's own doors relink.
            if ( LUA->IsType( 1, Type::Table ) )
            {
                LUA->GetField( 1, "doors" );
                const bool given = LUA->IsType( -1, Type::Table );
                LUA->Pop();
                if ( given ) map->doors = ReadDoors( LUA, 1 );
            }
            map->LinkDoors();
            {
                std::lock_guard<std::mutex> lock( g_sm.mutex );
                g_sm.map = map;
                g_sm.error.clear();
                g_sm.step = "loaded";
            }
            g_sm.phase = 2;
            g_sm.progress = 1.0f;
            Sync();
            LUA->PushBool( true );
            return 1;
        }

        LUA_FUNCTION( SoundMapInfo )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            LUA->CreateTable();
            LUA->PushNumber( double( map->regions.size() ) ); LUA->SetField( -2, "regions" );
            LUA->PushNumber( double( map->portals.size() ) ); LUA->SetField( -2, "portals" );
            LUA->PushNumber( double( map->doors.size() ) ); LUA->SetField( -2, "doors" );
            LUA->PushNumber( map->voxel ); LUA->SetField( -2, "voxel" );
            LUA->PushNumber( double( map->stats.airVoxels ) ); LUA->SetField( -2, "airVoxels" );
            LUA->PushNumber( double( map->stats.basins ) ); LUA->SetField( -2, "basins" );
            LUA->PushNumber( map->stats.seconds ); LUA->SetField( -2, "seconds" );
            LUA->PushNumber( double( map->MemoryBytes() ) ); LUA->SetField( -2, "bytes" );
            LUA->PushNumber( double( map->stats.peakBytes ) ); LUA->SetField( -2, "bakePeakBytes" );
            LUA->CreateTable();
            for ( int i = 0; i < 8; i++ ) { LUA->PushNumber( i + 1 ); LUA->PushNumber( map->stats.phaseSeconds[ i ] ); LUA->SetTable( -3 ); }
            LUA->SetField( -2, "phaseSeconds" );
            int linked = 0, outdoor = 0, spaces = 0;
            for ( const auto& p : map->portals ) linked += p.door >= 0 ? 1 : 0;
            for ( const auto& r : map->regions ) { outdoor += r.outdoor ? 1 : 0; spaces = std::max( spaces, r.space + 1 ); }
            LUA->PushNumber( linked ); LUA->SetField( -2, "portalsWithDoors" );
            LUA->PushNumber( outdoor ); LUA->SetField( -2, "outdoorRegions" );
            LUA->PushNumber( spaces > 0 ? spaces : double( map->regions.size() ) ); LUA->SetField( -2, "spaces" );
            LUA->PushNumber( map->stats.doorsLinked ); LUA->SetField( -2, "doorsLinked" );
            LUA->PushNumber( map->stats.doorsUnlinked ); LUA->SetField( -2, "doorsUnlinked" );
            return 1;
        }

        LUA_FUNCTION( SoundMapRegions )
        {
            auto map = Current();
            LUA->CreateTable();
            if ( !map ) return 1;
            for ( size_t i = 0; i < map->regions.size(); i++ )
            {
                const auto& r = map->regions[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                PushVec( LUA, r.mins ); LUA->SetField( -2, "mins" );
                PushVec( LUA, r.maxs ); LUA->SetField( -2, "maxs" );
                PushVec( LUA, r.centroid ); LUA->SetField( -2, "centroid" );
                LUA->PushNumber( r.volume ); LUA->SetField( -2, "volume" );
                LUA->CreateTable();
                for ( int b = 0; b < 3; b++ ) { LUA->PushNumber( b + 1 ); LUA->PushNumber( r.reverbTime[ b ] ); LUA->SetTable( -3 ); }
                LUA->SetField( -2, "rt60" );
                LUA->PushBool( r.outdoor ); LUA->SetField( -2, "outdoor" );
                LUA->PushNumber( r.skyFraction ); LUA->SetField( -2, "sky" );
                LUA->PushNumber( r.peak ); LUA->SetField( -2, "peak" );
                LUA->PushNumber( double( ( r.space >= 0 ? r.space : int( i ) ) + 1 ) ); LUA->SetField( -2, "space" );
                LUA->CreateTable();
                for ( size_t k = 0; k < r.portals.size(); k++ ) { LUA->PushNumber( double( k + 1 ) ); LUA->PushNumber( double( r.portals[ k ] + 1 ) ); LUA->SetTable( -3 ); }
                LUA->SetField( -2, "portals" );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        LUA_FUNCTION( SoundMapPortals )
        {
            auto map = Current();
            LUA->CreateTable();
            if ( !map ) return 1;
            for ( size_t i = 0; i < map->portals.size(); i++ )
            {
                const auto& p = map->portals[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                LUA->PushNumber( p.a + 1 ); LUA->SetField( -2, "a" );
                LUA->PushNumber( p.b + 1 ); LUA->SetField( -2, "b" );
                PushVec( LUA, p.center ); LUA->SetField( -2, "center" );
                PushVec( LUA, p.normal ); LUA->SetField( -2, "normal" );
                PushVec( LUA, p.axisU ); LUA->SetField( -2, "u" );
                PushVec( LUA, p.axisV ); LUA->SetField( -2, "v" );
                LUA->PushNumber( p.width ); LUA->SetField( -2, "width" );
                LUA->PushNumber( p.height ); LUA->SetField( -2, "height" );
                LUA->PushNumber( p.area ); LUA->SetField( -2, "area" );
                if ( p.door >= 0 && size_t( p.door ) < map->doors.size() )
                {
                    LUA->PushNumber( map->doors[ size_t( p.door ) ].entIndex ); LUA->SetField( -2, "door" );
                    LUA->PushString( map->doors[ size_t( p.door ) ].classname.c_str() ); LUA->SetField( -2, "doorClass" );
                }
                if ( p.doors.size() > 1 ) { LUA->PushNumber( double( p.doors.size() ) ); LUA->SetField( -2, "leaves" ); }
                if ( p.a >= 0 && p.b >= 0 && size_t( p.a ) < map->regions.size() && size_t( p.b ) < map->regions.size() )
                {
                    const int sa = map->regions[ size_t( p.a ) ].space;
                    LUA->PushBool( sa >= 0 && sa == map->regions[ size_t( p.b ) ].space ); LUA->SetField( -2, "joint" );
                }
                LUA->SetTable( -3 );
            }
            return 1;
        }

        LUA_FUNCTION( SoundMapRegionAt )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            const int r = map->RegionAt( { float( LUA->CheckNumber( 1 ) ), float( LUA->CheckNumber( 2 ) ), float( LUA->CheckNumber( 3 ) ) } );
            if ( r < 0 ) LUA->PushNil();
            else LUA->PushNumber( r + 1 );
            return 1;
        }

        LUA_FUNCTION( SoundMapClear )
        {
            (void)LUA;
            ShutdownSoundMap();
            return 0;
        }

        // pbs.SoundMapDoors() -> { { ent, class, mins, maxs }, ... } (nil without a map): the doors,
        // windows and breakables linked to portals, by their index in the map (1-based).
        LUA_FUNCTION( SoundMapDoors )
        {
            auto map = Current();
            if ( !map ) { LUA->PushNil(); return 1; }
            LUA->CreateTable();
            for ( size_t i = 0; i < map->doors.size(); i++ )
            {
                const soundmap::Door& d = map->doors[ i ];
                LUA->PushNumber( double( i + 1 ) );
                LUA->CreateTable();
                LUA->PushNumber( d.entIndex ); LUA->SetField( -2, "ent" );
                LUA->PushString( d.classname.c_str() ); LUA->SetField( -2, "class" );
                PushVec( LUA, d.mins ); LUA->SetField( -2, "mins" );
                PushVec( LUA, d.maxs ); LUA->SetField( -2, "maxs" );
                LUA->SetTable( -3 );
            }
            return 1;
        }

        // pbs.SoundMapSetDoor( index, open ): a door of the map (1-based) is open (1), shut (0) or
        // in between; sound through its portal follows.
        LUA_FUNCTION( SoundMapSetDoor )
        {
            const int index = int( LUA->CheckNumber( 1 ) ) - 1;
            const float open = float( LUA->CheckNumber( 2 ) );
            Sync();
            if ( g_source.setDoor && index >= 0 ) g_source.setDoor( index, std::clamp( open, 0.0f, 1.0f ) );
            return 0;
        }
    }

    void SetSoundMapSource( const SoundMapSource& source ) { g_source = source; }

    std::shared_ptr<const soundmap::SoundMap> CurrentSoundMap() { return Current(); }

    void ShutdownSoundMap()
    {
        Join();
        {
            std::lock_guard<std::mutex> lock( g_sm.mutex );
            g_sm.map.reset();
            g_sm.step.clear();
            g_sm.error.clear();
            g_sm.phase = 0;
            g_sm.progress = 0.0f;
        }
        Sync();
    }

    void RegisterSoundMapFunctions( ILuaBase* LUA )
    {
        struct Entry { const char* name; CFunc fn; };
        const Entry functions[] = {
            { "SoundMapBake", SoundMapBake }, { "SoundMapStatus", SoundMapStatus }, { "SoundMapCancel", SoundMapCancel }, { "SoundMapLoad", SoundMapLoad },
            { "SoundMapInfo", SoundMapInfo }, { "SoundMapRegions", SoundMapRegions }, { "SoundMapPortals", SoundMapPortals }, { "SoundMapRegionAt", SoundMapRegionAt },
            { "SoundMapClear", SoundMapClear }, { "SoundMapDoors", SoundMapDoors }, { "SoundMapSetDoor", SoundMapSetDoor },
        };
        for ( const Entry& e : functions )
        {
            LUA->PushCFunction( e.fn );
            LUA->SetField( -2, e.name );
        }
    }
}
