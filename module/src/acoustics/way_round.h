#pragma once
#include <cstdint>
#include <vector>
#include "../engine/coords.h"

namespace pbs::geo { struct World; }
namespace pbs::soundmap { class SoundMap; }

// The shortest way from one place to another within a room (or outdoors) past what stands between
// them, like a string pulled tight (beta14). The sound map's cubes of air say where a way can go: a
// search from cube to cube (A*) finds one wherever there is one. The string is then pulled straight
// against the map itself, so its corners lie on the real edges, not on the cubes.
namespace pbs::way
{
    enum class End : uint8_t
    {
        Found,
        Straight,     // they see each other: no corners
        Shut,         // no way in this room, or one end isn't in it
        TooLong,      // longer than asked for
        GaveUp,       // too many cubes
    };

    // Keeps its working memory from one search to the next: one per thread.
    class Search
    {
    public:
        // region: the room it stays in (with the rest of its space). detour: how much longer than the
        // straight line it may be, units. corners: from `from` to `to`, each a little out in the open.
        End Find( const geo::World& world, const soundmap::SoundMap& map, int region, Vec3 from, Vec3 to, float detour, std::vector<Vec3>& corners );

        int Cubes() const { return m_cubes; }   // looked at by the last search
        int Rays() const { return m_rays; }
        float Units() const { return m_units; }   // how long the last string is, tight on its edges

    private:
        struct Node { uint64_t key; float way; int before; };
        struct Item { float whole, left; int node; };

        End Cubewise( const geo::World& world, const soundmap::SoundMap& map, int region, int step, Vec3 from, Vec3 to, float most );
        int Put( uint64_t key );   // its node, made if there is none
        bool Clear( const geo::World& world, Vec3 a, Vec3 b );
        void Pull( const geo::World& world, std::vector<Vec3>& string );

        std::vector<Node> m_nodes;
        std::vector<int> m_table;                // open addressing: a node, or -1
        std::vector<uint32_t> m_used;            // its places taken, to empty it again
        std::vector<uint8_t> m_done;
        std::vector<Item> m_open;
        std::vector<Vec3> m_path;                // the last cube way, ends included
        int m_cubes = 0, m_rays = 0;
        float m_units = 0.0f;
    };
}
