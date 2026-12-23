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
        const std::function<bool( Vec3, Vec3 )>& visible, std::vector<Ray>& rays, float through, bool blocks, float outdoors )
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
            float passes[ 3 ] = { 1.0f, 1.0f, 1.0f }, quiet[ 3 ] = { 1.0f, 1.0f, 1.0f }, mass = 0.0f, thickest = 0.0f, middle = 0.0f;
            int layers = 0;
            float covered = 0.0f;   // of the line, by the layers counted
            for ( size_t k = 0; k < spans.size(); )
            {
                const size_t from = k;
                Layer run = spans[ k++ ];
                while ( k < spans.size() && spans[ k ].t0 <= run.t1 + 1e-3f ) { run.t1 = std::max( run.t1, spans[ k ].t1 ); k++; }
                if ( run.t1 >= 0.999f ) break;   // too thick
                float layer[ 3 ];
                LayersTransmission( materials, &spans[ from ], k - from, UnitsToMetres( length ), layer );
                for ( int c = 0; c < 3; c++ ) passes[ c ] *= layer[ c ];
                LayersTransmission( materials, &spans[ from ], k - from, UnitsToMetres( length ), layer, true );
                for ( int c = 0; c < 3; c++ ) quiet[ c ] *= layer[ c ];
                // Its mass: each layer's own (where two overlap, the first one's).
                for ( size_t j = from, end = k; j < end; j++ )
                {
                    const float starts = j == from ? spans[ j ].t0 : std::max( spans[ j ].t0, covered );
                    const AcousticMaterial& m = materials[ size_t( spans[ j ].material ) ];
                    const float metres = UnitsToMetres( std::max( 0.0f, spans[ j ].t1 - starts ) * length );
                    mass += m.density * ( m.most > 0.0f && !m.skin ? std::min( metres, m.most * m.referenceMetres ) : metres );
                    covered = std::max( covered, spans[ j ].t1 );
                }
                if ( run.t1 - run.t0 > thickest ) { thickest = run.t1 - run.t0; middle = 0.5f * ( run.t0 + run.t1 ) * length - 1.0f; }
                layers++;
                // A little into the air behind this layer: which room is it? Less than 32 units to the
                // next layer is the hollow inside a wall, not a room.
                const float gap = ( ( k < spans.size() ? spans[ k ].t0 : 1.0f ) - run.t1 ) * length;
                if ( gap < 32.0f && k < spans.size() ) continue;
                if ( gap < 8.0f ) break;                  // beyond reach
                const int space = SpaceAt( map, a - ray.normal * ( run.t1 * length + std::min( 24.0f, gap * 0.5f ) ) );
                if ( space < 0 ) continue;                // outside the map between two shells
                // A pillar: your own room goes on behind it. But a roof out in the open (a shelter, a
                // bridge) carries steps on it down to you.
                ray.own = space == listenerSpace;
                if ( ray.own && ( outdoors < 0.05f || ray.normal.z > -0.7f ) ) break;
                ray.space = space;
                ray.depth = run.t1 * length - 1.0f;
                ray.middle = middle;
                ray.mass = mass;
                ray.layers = layers;
                // A wall of your own room gives off into it. One seen through an open door gives off
                // into the room behind that door: you see it (share), but it doesn't fill yours.
                if ( SpaceAt( map, a + ray.normal * 15.0f ) == listenerSpace )
                {
                    // The ray's share of the sphere, laid on the wall.
                    const float away = UnitsToMetres( kReach * t );
                    ray.area = away * away * ( 12.566371f / float( kRays ) ) / std::max( 0.1f, std::fabs( Dot( ray.normal, ray.dir ) ) );
                }
                WallPasses( passes, passes, 1.0f, through, ray.passes );
                WallPasses( passes, quiet, blocks ? 0.0f : 1.0f, through, ray.quiet );
                ray.through = ray.own ? through * outdoors : through;
                break;
            }
        }
    }

    void ContactLossDb( float mass, float out[ 3 ] )
    {
        const float low = std::clamp( 11.0f + 10.5f * std::log2( std::max( 1.0f, mass ) / 460.0f ), 6.0f, 30.0f );
        out[ 0 ] = low;
        out[ 1 ] = low + 12.0f;
        out[ 2 ] = low + 26.0f;
    }

    soundmap::WallSound Hear( const std::vector<Ray>& rays, int sourceSpace, Vec3 listener, Vec3 source, const std::function<bool( Vec3, Vec3 )>& visible,
        int level, const std::function<bool( Vec3 )>& solid )
    {
        soundmap::WallSound out;
        if ( rays.empty() || sourceSpace < 0 ) return out;
        const float loud = LoudShare( level );
        Vec3 sum{ 0, 0, 0 };
        float weight = 0.0f, nearest = kAgainst;
        const Ray* beside = nullptr;                          // the wall it leans on
        struct Under { const Ray* ray = nullptr; float gap = 0.0f, off = 1e30f; };
        Under under, own;                                     // the ceiling it stands on: nearest to it, and the same of your own room
        for ( const Ray& ray : rays )
        {
            if ( ray.space < 0 ) continue;
            // How far the sound is from this wall's other side.
            const float gap = Dot( ray.point - ray.normal * ray.depth - source, ray.normal );
            if ( ray.normal.z < -0.7f && gap > -8.0f && gap < kTouching )
            {
                // Yours, and the sound is on it, whichever room that is up there.
                const float off = Length( source + ray.normal * ( gap + ray.depth ) - ray.point );
                if ( off < under.off ) under = { &ray, gap, off };
                if ( ray.area > 0.0f && off < own.off ) own = { &ray, gap, off };
            }
            if ( ray.own || ray.space != sourceSpace ) continue;
            float w = 0.0f;
            for ( int b = 0; b < 3; b++ )
            {
                const float passes = loud <= 0.0f ? ray.quiet[ b ] : loud >= 1.0f || ray.quiet[ b ] >= ray.passes[ b ] ? ray.passes[ b ] : ray.passes[ b ] * std::pow( ray.quiet[ b ] / ray.passes[ b ], 1.0f - loud );
                const float through = passes * passes;
                out.share[ b ] += through;
                out.leak[ b ] += through * ray.area;
                if ( b == 1 ) w = through;
            }
            sum = sum + ray.dir * w;
            weight += w;
            if ( ray.normal.z >= -0.7f && gap > -8.0f && gap < nearest ) { nearest = gap; beside = &ray; }
        }
        for ( float& s : out.share ) s /= float( rays.size() );
        const float length = Length( sum );
        if ( weight > 0.0f && length > 1e-12f )
        {
            out.heard = true;
            out.dir = sum * ( 1.0f / length );
            out.focus = std::min( 1.0f, length / weight );
        }
        auto touch = [ & ]( const Ray& ray, Vec3 from, float more, float aside )
        {
            out.contact = true;
            out.contactFrom = from;
            out.contactAside = aside;
            ContactLossDb( ray.mass, out.contactLoss );
            for ( float& loss : out.contactLoss ) loss = std::max( 0.0f, loss + more - 20.0f * std::log10( ray.through ) );
        };
        // From the place on your side right across from it, when you see that.
        auto straight = [ & ]( const Ray& ray, float gap )
        {
            const Vec3 from = source + ray.normal * ( gap + ray.depth );
            if ( solid && !solid( from - ray.normal * ray.middle ) ) return false;   // no floor there: beside it, or over a hole
            if ( !visible( listener, from + ray.normal * 2.0f ) ) return false;
            touch( ray, from, 0.0f, 0.0f );
            return true;
        };
        if ( under.ray && straight( *under.ray, under.gap ) ) return out;
        if ( beside && straight( *beside, nearest ) ) return out;
        if ( !own.ray || !solid ) return out;
        // Else along the slab towards you, as long as it goes on, to where you see the ceiling.
        const Ray& ray = *own.ray;
        const Vec3 spot = source + ray.normal * ( own.gap + ray.depth );
        const Vec3 over = listener - ray.normal * Dot( listener - ray.point, ray.normal );
        const float whole = Length( over - spot ), reach = std::min( whole, kCarries / kMetresPerUnit );
        const Vec3 along = whole > 1e-3f ? ( over - spot ) * ( 1.0f / whole ) : Vec3{ 0, 0, 0 };
        const auto sees = [ & ]( float at ) { return visible( listener, spot + along * at + ray.normal * 2.0f ); };
        constexpr float kStep = 32.0f;
        for ( float last = 0.0f, at = 0.0f;; last = at, at = std::min( reach, at + kStep ) )
        {
            if ( !solid( spot + along * at - ray.normal * ray.middle ) ) return out;
            if ( at > 0.0f && sees( at ) )
            {
                float hidden = last, seen = at;
                for ( int i = 0; i < 4; i++ ) { const float mid = 0.5f * ( hidden + seen ); ( sees( mid ) ? seen : hidden ) = mid; }
                const float aside = UnitsToMetres( seen ), left = std::clamp( ( kCarries - aside ) / ( kCarries - kFades ), 0.0f, 1.0f );
                const float fade = left * left * ( 3.0f - 2.0f * left );
                if ( fade > 1e-3f ) touch( ray, spot + along * seen, std::min( kMostAlongDb, kJunctionDb + kAlongDb * aside ) - 20.0f * std::log10( fade ), aside );
                return out;
            }
            if ( at >= reach ) return out;
        }
    }
}
