#include "wall_sound.h"

#include "../engine/coords.h"
#include "occlusion.h"

#include <algorithm>
#include <cmath>

namespace pbs::walls
{
    namespace
    {
        float Length( Vec3 v ) { return std::sqrt( Dot( v, v ) ); }

        // Even over the sphere (a Fibonacci spiral).
        const std::vector<Vec3>& Sphere()
        {
            static const std::vector<Vec3> dirs = []
            {
                std::vector<Vec3> out;
                const float turn = 3.14159265f * ( 3.0f - std::sqrt( 5.0f ) );
                for ( int i = 0; i < kRays; i++ )
                {
                    const float z = 1.0f - 2.0f * ( float( i ) + 0.5f ) / float( kRays ), r = std::sqrt( std::max( 0.0f, 1.0f - z * z ) );
                    out.push_back( { r * std::cos( turn * float( i ) ), r * std::sin( turn * float( i ) ), z } );
                }
                return out;
            }();
            return dirs;
        }

        int SpaceAt( const soundmap::SoundMap& map, Vec3 p )
        {
            const int r = map.RegionAt( p, 1 );
            if ( r < 0 || size_t( r ) >= map.regions.size() ) return -1;
            const int space = map.regions[ size_t( r ) ].space;
            return space >= 0 ? space : r;
        }
    }

    void Look( const geo::World& world, const std::vector<AcousticMaterial>& materials, const soundmap::SoundMap& map, Vec3 listener, int listenerSpace,
        const std::function<bool( Vec3, Vec3 )>& visible, std::vector<Ray>& rays, float through )
    {
        const std::vector<Vec3>& sphere = Sphere();
        rays.assign( sphere.size(), Ray{} );
        if ( through <= 0.0f ) return;   // nothing goes through anything
        std::vector<Layer> spans;
        for ( size_t i = 0; i < sphere.size(); i++ )
        {
            Ray& ray = rays[ i ];
            ray.dir = sphere[ i ];
            int hit = -1;
            const float t = world.FirstHit( listener, listener + ray.dir * kReach, &hit );
            if ( t >= 1.0f || hit < 0 ) continue;   // nothing near, or the ground
            ray.point = listener + ray.dir * ( kReach * t );
            // The face it met: the one the point lies on that looks at the listener.
            float best = -1e30f;
            for ( const geo::Plane& p : world.solids[ size_t( hit ) ].planes )
            {
                const float off = Dot( p.normal, ray.point ) - p.dist;
                if ( Dot( p.normal, ray.dir ) < -1e-4f && off > best ) { best = off; ray.normal = p.normal; }
            }
            if ( best < -1.0f || !visible( listener, ray.point - ray.dir * 2.0f ) ) continue;

            // Straight through it, layer by layer, to the first room behind.
            const Vec3 a = ray.point + ray.normal, b = ray.point - ray.normal * kDeepest;
            const float length = kDeepest + 1.0f;
            spans.clear();
            world.TraceSolids( a, b, [ & ]( const geo::ConvexSolid& solid, float t0, float t1 )
            {
                if ( solid.kind != geo::SolidKind::Block ) return;
                const int m = solid.surface >= 0 && size_t( solid.surface ) < world.surfaceMaterial.size() ? world.surfaceMaterial[ size_t( solid.surface ) ] : 0;
                spans.push_back( { t0, t1, m >= 0 && size_t( m ) < materials.size() ? m : 0, geo::Squareness( solid, a, b, t0, t1 ) } );
            } );
            std::sort( spans.begin(), spans.end(), []( const Layer& x, const Layer& y ) { return x.t0 < y.t0; } );
            float passes[ 3 ] = { 1.0f, 1.0f, 1.0f }, metres = 0.0f;
            int layers = 0;
            for ( size_t k = 0; k < spans.size(); )
            {
                const size_t from = k;
                Layer run = spans[ k++ ];
                while ( k < spans.size() && spans[ k ].t0 <= run.t1 + 1e-3f ) { run.t1 = std::max( run.t1, spans[ k ].t1 ); k++; }
                if ( run.t1 >= 0.999f ) break;   // too thick
                float layer[ 3 ];
                LayersTransmission( materials, &spans[ from ], k - from, UnitsToMetres( length ), layer );
                for ( int c = 0; c < 3; c++ ) passes[ c ] *= layer[ c ];
                metres += UnitsToMetres( ( run.t1 - run.t0 ) * length );
                layers++;
                // A little into the air behind this layer: which room is it? Less than 32 units to the
                // next layer is the hollow inside a wall, not a room.
                const float gap = ( ( k < spans.size() ? spans[ k ].t0 : 1.0f ) - run.t1 ) * length;
                if ( gap < 32.0f && k < spans.size() ) continue;
                if ( gap < 8.0f ) break;                  // beyond reach
                const int space = SpaceAt( map, a - ray.normal * ( run.t1 * length + std::min( 24.0f, gap * 0.5f ) ) );
                if ( space < 0 ) continue;                // outside the map between two shells
                if ( space == listenerSpace ) break;      // a pillar: your own room goes on behind it
                ray.space = space;
                ray.depth = run.t1 * length - 1.0f;
                ray.metres = metres;
                ray.layers = layers;
                // A wall of your own room gives off into it. One seen through an open door gives off
                // into the room behind that door: you see it (share), but it doesn't fill yours.
                if ( SpaceAt( map, a + ray.normal * 15.0f ) == listenerSpace )
                {
                    // The ray's share of the sphere, laid on the wall.
                    const float away = UnitsToMetres( kReach * t );
                    ray.area = away * away * ( 12.566371f / float( kRays ) ) / std::max( 0.1f, std::fabs( Dot( ray.normal, ray.dir ) ) );
                }
                for ( int c = 0; c < 3; c++ ) ray.passes[ c ] = std::min( 1.0f, passes[ c ] * through );
                ray.through = through;
                break;
            }
        }
    }

    void ContactLossDb( float metres, int layers, float out[ 3 ] )
    {
        const float thick = 3.0f * std::log2( std::max( 0.02f, metres ) / 0.1f );
        const float low = std::clamp( 8.0f + thick, 5.0f, 20.0f ) + ( layers > 1 ? 8.0f : 0.0f );
        out[ 0 ] = low;
        out[ 1 ] = low + 14.0f;
        out[ 2 ] = low + 34.0f;
    }

    soundmap::WallSound Hear( const std::vector<Ray>& rays, int sourceSpace, Vec3 listener, Vec3 source, const std::function<bool( Vec3, Vec3 )>& visible )
    {
        soundmap::WallSound out;
        if ( rays.empty() || sourceSpace < 0 ) return out;
        Vec3 sum{ 0, 0, 0 };
        float weight = 0.0f, nearest = kTouching;
        const Ray* under = nullptr;
        for ( const Ray& ray : rays )
        {
            if ( ray.space != sourceSpace ) continue;
            for ( int b = 0; b < 3; b++ )
            {
                const float through = ray.passes[ b ] * ray.passes[ b ];
                out.share[ b ] += through;
                out.leak[ b ] += through * ray.area;
            }
            const float w = ray.passes[ 1 ] * ray.passes[ 1 ];
            sum = sum + ray.dir * w;
            weight += w;
            // How far the sound is from this wall's other side.
            const float gap = Dot( ray.point - ray.normal * ray.depth - source, ray.normal );
            const bool ceiling = ray.normal.z < -0.7f;   // yours: the sound is over it
            if ( gap > -8.0f && gap < std::min( nearest, ceiling ? kTouching : kAgainst ) ) { nearest = gap; under = &ray; }
        }
        for ( float& s : out.share ) s /= float( rays.size() );
        const float length = Length( sum );
        if ( weight > 0.0f && length > 1e-12f )
        {
            out.heard = true;
            out.dir = sum * ( 1.0f / length );
            out.focus = std::min( 1.0f, length / weight );
        }
        if ( under )
        {
            // The place on your side right across from it.
            const Vec3 from = source + under->normal * ( nearest + under->depth );
            if ( visible( listener, from + under->normal * 2.0f ) )
            {
                out.contact = true;
                out.contactFrom = from;
                ContactLossDb( under->metres, under->layers, out.contactLoss );
                for ( float& loss : out.contactLoss ) loss = std::max( 0.0f, loss - 20.0f * std::log10( under->through ) );
            }
        }
        return out;
    }
}
