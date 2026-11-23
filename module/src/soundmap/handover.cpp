#include "handover.h"

namespace pbs::soundmap
{
    ReadyMap Prepare( std::shared_ptr<const SoundMap> map )
    {
        ReadyMap ready;
        ready.map = std::move( map );
        if ( ready.map ) ready.propagator = std::make_shared<const Propagator>( *ready.map );
        return ready;
    }

    bool LoadReady( const std::wstring& path, const cache::Key& key, const std::vector<Door>* doors,
                    const std::vector<BakedMaterial>& materials, ReadyMap& out, std::string& error )
    {
        out = ReadyMap{};
        std::vector<uint8_t> payload;
        if ( !cache::Read( path, key, payload, error ) ) return false;
        auto map = std::make_shared<SoundMap>();
        if ( !map->Unpack( payload, error ) ) return false;
        payload = std::vector<uint8_t>();
        // Doors are linked now, with the doors as the server lists them this session (closed pose),
        // not as they were at bake time: a door that spawned open, or a changed door, never needs a
        // new bake (round 11, A6). Without a list, the bake's own doors relink.
        if ( doors ) map->doors = *doors;
        map->LinkDoors();
        // Materials changed since the bake: their reverb follows without a re-bake (round 12, B6).
        map->RecomputeAcoustics( materials );
        out = Prepare( std::move( map ) );
        return true;
    }
}
