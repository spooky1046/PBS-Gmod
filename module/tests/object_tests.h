#pragma once

// Cars, props and contraptions that block sound (beta10, plan P2; Occlusion::SetShapeObject).
// Included by soundmap_tests.cpp.

namespace objecttests
{
    // How much quieter a sound gets than in the open, dB per band (400 Hz, 2.5 kHz, 10 kHz).
    std::array<double, 3> Quieter( const DirectPath& d, Vec3 l, Vec3 s )
    {
        const DistanceSettings ds;
        std::array<double, 3> out{};
        const float open = DistanceGain( UnitsToMetres( std::sqrt( Dot( s - l, s - l ) ) ), 75, ds );
        const float further = d.bent ? std::min( 1.0f, DistanceGain( UnitsToMetres( d.bendLength ), 75, ds ) / std::max( 1e-6f, open ) ) : 0.0f;
        for ( int k = 0; k < 3; k++ )
        {
            const float t = d.transmission[ k ], b = d.bent ? d.bend[ k ] * further : 0.0f;
            const float blocked = std::min( 1.0f, std::sqrt( t * t + b * b ) );
            out[ size_t( k ) ] = -20.0 * std::log10( std::max( 1e-6, double( d.occlusion + ( 1.0f - d.occlusion ) * blocked ) ) );
        }
        return out;
    }

    // A field with a sky over it.
    Scene Field()
    {
        Scene s( 0.1f );
        s.Shell( { -4000, -4000, 0 }, { 4000, 4000, 2000 } );
        s.world->solids[ 1 ].surface = 1;
        s.Finish();
        return s;
    }

    OcclusionSettings GameSettings()
    {
        OcclusionSettings os;
        const float floorBending[ 3 ] = { 0.07f, 0.03f, 0.01f };   // cl_map.lua FLOOR_BENDING
        std::copy( floorBending, floorBending + 3, os.floor );
        return os;
    }

    geo::Transform At( Vec3 p, float yaw = 0.0f ) { return geo::Transform::FromAngles( p, { 0, yaw, 0 } ); }

    void TestObjects()
    {
        std::puts( "cars, props and contraptions block sound" );
        Scene s = Field();
        // A car: its body and its cabin, 4.5 x 2 x 1.6 m.
        std::vector<std::vector<Vec3>> car = BoxHull( { -90, -40, 8 }, { 90, 40, 40 } );
        car.push_back( BoxHull( { -45, -36, 40 }, { 50, 36, 66 } )[ 0 ] );
        {
            Occlusion o( 4 );
            o.SetSettings( GameSettings() );
            o.SetWorld( s.world, s.materials );
            const Vec3 crouched{ 0, -90, 36 }, standing{ 0, -90, 90 }, shot{ 0, 500, 36 }, engine{ 60, 0, 30 };
            Check( !o.SetShapeObject( 5, "car", 5, At( { 0, 0, 0 } ) ), "a thing whose shape PBS doesn't know yet is asked for" );
            o.SetShape( "car", car, 0 );
            const bool placed = o.SetShapeObject( 5, "car", 5, At( { 0, 0, 0 } ) );
            const DirectPath hidden = o.Compute( crouched, shot );
            const auto low = Quieter( hidden, crouched, shot );
            const auto over = Quieter( o.Compute( standing, shot + Vec3{ 0, 0, 40 } ), standing, shot );
            Check( placed && hidden.bent && low[ 1 ] > 4.0 && low[ 1 ] < 10.0 && low[ 0 ] < low[ 1 ] - 1.5 && low[ 1 ] < low[ 2 ] - 3.0 && over[ 1 ] < 1.0,
                Fmt( "crouched behind a car a shot is %.0f / %.0f / %.0f dB quieter (low, mid, high), so duller; looking over it %.1f dB", low[ 0 ], low[ 1 ], low[ 2 ], over[ 1 ] ) );

            // Its own sounds, and yours when you sit in it.
            const auto own = Quieter( o.Compute( crouched, engine + Vec3{ 0, 30, 20 }, 5 ), crouched, engine );
            const auto radio = Quieter( o.Compute( crouched, engine ), crouched, engine );   // no owner known, but inside the bonnet
            o.SetOwnGroup( 5 );
            const auto driving = Quieter( o.Compute( { 0, 0, 58 }, shot ), { 0, 0, 58 }, shot );
            o.SetOwnGroup( 0 );
            const auto seat = Quieter( o.Compute( { 0, 45, 30 }, { 0, -500, 30 } ), { 0, 45, 30 }, { 0, -500, 30 } );
            Check( own[ 1 ] < 0.01 && radio[ 1 ] < 0.01 && driving[ 1 ] < 0.01 && seat[ 1 ] > 4.0, Fmt( "a car doesn't muffle its own engine (%.1f dB) nor a sound inside it (%.1f dB), nor what you hear while you drive it (%.1f dB); pressed against its side it does (%.0f dB)", own[ 1 ], radio[ 1 ], driving[ 1 ], seat[ 1 ] ) );

            // It drives off, comes back turned, and is removed.
            o.MoveObject( 5, At( { 900, 0, 0 } ) );
            const auto gone = Quieter( o.Compute( crouched, shot ), crouched, shot );
            o.MoveObject( 5, At( { 0, 200, 0 }, 90.0f ) );
            const auto back = Quieter( o.Compute( crouched, shot ), crouched, shot );
            o.RemoveObject( 5 );
            const auto removed = Quieter( o.Compute( crouched, shot ), crouched, shot );
            Check( gone[ 1 ] < 0.01 && back[ 1 ] > 3.0 && removed[ 1 ] < 0.01 && o.Stats().objects == 0, Fmt( "it drives off: %.1f dB; stops further on, turned: %.0f dB; removed: %.1f dB", gone[ 1 ], back[ 1 ], removed[ 1 ] ) );
        }
        {
            // A wall of 7 x 3 crates against one slab of the same size: the way round is the same.
            const Vec3 you{ 0, -120, 50 }, sound{ 10, 300, 50 };
            Occlusion crates( 1 ), slab( 1 );
            for ( Occlusion* o : { &crates, &slab } ) { o->SetSettings( GameSettings() ); o->SetWorld( s.world, s.materials ); }
            crates.SetShape( "crate", BoxHull( { -20, -20, 0 }, { 20, 20, 40 } ), 0 );
            for ( int x = 0; x < 7; x++ )
                for ( int z = 0; z < 3; z++ ) crates.SetShapeObject( 100 + x * 3 + z, "crate", 0, At( { -120.0f + 41.0f * float( x ), 0, 41.0f * float( z ) } ) );
            slab.SetShape( "slab", BoxHull( { -140, -20, 0 }, { 146, 20, 122 } ), 0 );
            slab.SetShapeObject( 1, "slab", 0, geo::Transform{} );
            const DirectPath a = crates.Compute( you, sound ), b = slab.Compute( you, sound );
            const auto qa = Quieter( a, you, sound ), qb = Quieter( b, you, sound );
            Check( a.bent && b.bent && std::fabs( qa[ 1 ] - qb[ 1 ] ) < 1.5 && std::fabs( qa[ 0 ] - qb[ 0 ] ) < 1.5 && qa[ 1 ] > 4.0,
                Fmt( "a wall of 21 crates is as good as one solid wall: %.1f / %.1f / %.1f dB quieter against %.1f / %.1f / %.1f", qa[ 0 ], qa[ 1 ], qa[ 2 ], qb[ 0 ], qb[ 1 ], qb[ 2 ] ) );
            // The same slab as a door or a part of the map keeps the rule for corners.
            slab.SetHullObject( 1, BoxHull( { -140, -20, 0 }, { 146, 20, 122 } ), 0, geo::Transform{} );
            const auto qw = Quieter( slab.Compute( you, sound ), you, sound );
            OcclusionSettings strong = GameSettings();
            strong.things = 2.0f;
            crates.SetSettings( strong );
            const auto qs = Quieter( crates.Compute( you, sound ), you, sound );
            crates.SetSettings( GameSettings() );
            Check( qw[ 1 ] < qa[ 1 ] - 1.0 && qs[ 1 ] > qa[ 1 ] + 2.0, Fmt( "a door that size keeps the corners' rule (%.1f dB), and \"strong\" takes more (%.1f dB)", qw[ 1 ], qs[ 1 ] ) );
            // Sidestepping out from behind it: no jump.
            double worst = 0.0, last = 0.0;
            Occlusion::BendHold hold;
            for ( int i = 0; i <= 260; i++ )   // 1.5 units a pass: 60 units/s... a walk out and into sight
            {
                const Vec3 l{ float( i ) * 1.5f, -120, 50 };
                const double q = Quieter( crates.ComputeHold( l, sound, hold, i % 4 == 0 ), l, sound )[ 1 ];
                if ( i > 0 ) worst = std::max( worst, std::fabs( q - last ) );
                last = q;
            }
            Check( worst < 6.0 && last < 0.5, Fmt( "walking out from behind it the sound opens up without a jump (at most %.1f dB between two passes, %.1f dB at the end)", worst, last ) );
        }
        {
            // What hundreds of them cost: a building server's yard, 64 sounds round you.
            auto measure = [ & ]( int count, double& buildUs )
            {
                Occlusion o( 1 );
                o.SetSettings( GameSettings() );
                o.SetWorld( s.world, s.materials );
                o.SetShape( "prop", BoxHull( { -24, -24, 0 }, { 24, 24, 48 } ), 0 );
                uint32_t seed = 7;
                auto rnd = [ & ]( float lo, float hi ) { seed = seed * 1664525u + 1013904223u; return lo + ( hi - lo ) * float( seed >> 8 ) / 16777216.0f; };
                for ( int i = 0; i < count; i++ ) o.SetShapeObject( 10 + i, "prop", 0, At( { rnd( -1500, 1500 ), rnd( -1500, 1500 ), rnd( 0, 100 ) }, rnd( 0, 90 ) ) );
                std::vector<Vec3> sounds;
                for ( int i = 0; i < 64; i++ ) sounds.push_back( { rnd( -1500, 1500 ), rnd( -1500, 1500 ), rnd( 20, 120 ) } );
                std::vector<Occlusion::BendHold> holds( 64 );
                double best = 1e9;
                buildUs = 1e9;
                for ( int pass = 0; pass < 24; pass++ )
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    for ( int i = 0; i < 64; i++ ) o.ComputeHold( { 0, 0, 64 }, sounds[ size_t( i ) ], holds[ size_t( i ) ], ( pass + i ) % 4 == 0 );
                    if ( pass >= 4 ) best = std::min( best, std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count() );
                    // Every one of them moving at once.
                    for ( int i = 0; i < count; i++ ) o.MoveObject( 10 + i, At( { rnd( -1500, 1500 ), rnd( -1500, 1500 ), rnd( 0, 100 ) } ) );
                    const auto t1 = std::chrono::steady_clock::now();
                    o.Compute( { 0, 0, 1900 }, { 0, 10, 1900 } );   // folds the moves in
                    buildUs = std::min( buildUs, std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t1 ).count() );
                }
                return best;
            };
            double none, few, many;
            const double empty = measure( 0, none ), some = measure( 96, few ), lots = measure( 384, many );
            Check( lots < 12.0 && many < 1500.0, Fmt( "64 sounds among props, background work per pass: %.2f ms with none, %.2f ms with 96, %.2f ms with 384 (a pass every 25 ms); all 384 moving at once adds %.0f us (96: %.0f us)", empty, some, lots, many, few ) );
        }
    }
}
