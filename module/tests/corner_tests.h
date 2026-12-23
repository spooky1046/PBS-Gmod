// beta15: buildings and hills between you and a sound out in the open (soundmap::OutdoorEdgeDb,
// Occlusion::Finish and Broad; docs/BETA14_PLAN.md, B). Included by soundmap_tests.cpp.

namespace cornertests
{
    double Db( float amplitude ) { return 20.0 * std::log10( std::max( 1e-9f, amplitude ) ); }

    // A yard of 76 x 76 m open to the sky, with whatever `build` puts into it, baked.
    struct Yard
    {
        Scene s{ 0.1f };
        std::shared_ptr<SoundMap> m = std::make_shared<SoundMap>();
        Occlusion o{ 4 };
        OcclusionSettings set;
        bool ok = false;
        template <class F> Yard( std::vector<Vec3> seeds, F&& build )
        {
            SkyYard( s, 1500.0f, 900.0f );
            build( s );
            ok = s.Bake( *m, std::move( seeds ) );
            for ( float& f : set.floor ) f = 0.0f;
            set.walls = true;
            o.SetWorld( s.world, s.materials );
            o.SetSoundMap( m );
            o.SetSettings( set );
        }
        DirectPath At( Vec3 you, Vec3 sound, int level = 75, float farCorners = 1.0f )
        {
            if ( set.farCorners != farCorners ) { set.farCorners = farCorners; o.SetSettings( set ); }
            return o.Compute( you, sound, 0, level );
        }
    };

    // What reaches you of a sound outside, middle band, dB: in view, straight through and round, as the
    // engine adds them.
    double Reaches( const DirectPath& p, int band = 1 )
    {
        const double straight = p.occlusion + ( 1.0 - p.occlusion ) * p.transmission[ band ], round = p.bent ? ( 1.0 - p.occlusion ) * p.bend[ band ] : 0.0;
        return 10.0 * std::log10( std::max( 1e-12, straight * straight + round * round ) );
    }

    void TestBehindBuildings()
    {
        std::puts( "behind a house, on a roof, behind a garden wall" );
        // A solid house 12.7 x 10 x 4 m, a shelter's roof on two posts, a wall as high as your chest.
        Yard y( { { 0, -500, 64 } }, []( Scene& s )
        {
            s.Add( { -250, -200, 0 }, { 250, 200, 160 } );
            s.Add( { 700, -150, 128 }, { 1000, 150, 144 } );
            s.Add( { 700, -150, 0 }, { 716, -134, 128 } );
            s.Add( { 984, 134, 0 }, { 1000, 150, 128 } );
            s.Add( { -1100, -8, 0 }, { -500, 8, 52 } );
        } );
        if ( !y.ok ) { Check( false, "the yard bakes" ); return; }
        const auto open = [ & ]( Vec3 p ) { const int r = y.m->RegionAt( p ); return r < 0 ? -1.0f : soundmap::OutdoorPlaces( *y.m )[ size_t( r ) ]; };
        Check( open( { 0, -500, 64 } ) > 0.9f && open( { 850, 0, 64 } ) > 0.8f, Fmt( "the yard counts as out in the open (%.2f), and so does the air under the shelter (%.2f)", open( { 0, -500, 64 } ), open( { 850, 0, 64 } ) ) );
        // By hand: over the roof, 500 -> 200 -> -200 -> -500 along and 96 units up. At each edge 8.4 units
        // (0.21 m) longer: 10.3, 18.0 and 22 dB, so 18 / 23 / 28 for both; a gun half of it.
        const Vec3 you{ 0, -500, 64 }, there{ 0, 500, 64 };
        const DirectPath step = y.At( you, there ), gun = y.At( you, there, 140 ), was = y.At( you, there, 75, 0.0f );
        Check( step.bent && std::fabs( Db( step.bend[ 0 ] ) + 18.0 ) < 1.5 && std::fabs( Db( step.bend[ 1 ] ) + 23.0 ) < 0.5 && std::fabs( Db( step.bend[ 2 ] ) + 28.0 ) < 0.5,
            Fmt( "a step behind the house: %.1f / %.1f / %.1f dB (until now %.1f / %.1f / %.1f)", Db( step.bend[ 0 ] ), Db( step.bend[ 1 ] ), Db( step.bend[ 2 ] ), Db( was.bend[ 0 ] ), Db( was.bend[ 1 ] ), Db( was.bend[ 2 ] ) ) );
        Check( gun.bent && std::fabs( Db( gun.bend[ 1 ] ) + 11.5 ) < 0.5 && Db( was.bend[ 1 ] ) > -10.0, Fmt( "a gun there: %.1f dB", Db( gun.bend[ 1 ] ) ) );
        const DirectPath wall = y.At( { -800, -60, 40 }, { -800, 60, 8 } ), old = y.At( { -800, -60, 40 }, { -800, 60, 8 }, 75, 0.0f );
        Check( wall.bent && Db( wall.bend[ 1 ] ) < -14.0 && Db( old.bend[ 1 ] ) > -6.0, Fmt( "feet behind a wall as high as your chest: %.1f dB (until now %.1f)", Db( wall.bend[ 1 ] ), Db( old.bend[ 1 ] ) ) );
        const Vec3 under{ 850, 0, 64 }, on{ 850, 0, 146 };
        const DirectPath roof = y.At( under, on ), before = y.At( under, on, 75, 0.0f );
        Check( roof.bent && Db( roof.bend[ 1 ] ) < -17.0 && Db( before.bend[ 1 ] ) > -12.0, Fmt( "a step on the shelter's roof over you: %.1f dB (until now %.1f)", Db( roof.bend[ 1 ] ), Db( before.bend[ 1 ] ) ) );
        // Past the corner of the house in steps of 10 cm: no jump, and all of it is taken a few metres in.
        double worst = 0.0, last = 0.0, least = 0.0;
        for ( int i = 0; i <= 150; i++ )
        {
            const double now = Reaches( y.At( { 600.0f - 4.0f * float( i ), -500, 64 }, { 300, 500, 64 } ) );
            if ( i ) worst = std::max( worst, std::fabs( now - last ) );
            last = now;
            least = std::min( least, now );
        }
        Check( worst < 4.0 && least < -16.0, Fmt( "walking in behind the house: %.1f dB a step of 10 cm at most, down to %.1f dB", worst, least ) );
    }

    // Trunks, lamp posts and cars: sound comes past both sides of them.
    void TestTreesAndCars()
    {
        std::puts( "walking past trees and cars" );
        for ( const bool props : { false, true } )
        {
            Yard y( { { 0, -100, 64 } }, [ & ]( Scene& s )
            {
                for ( float x = -400; x <= 400; x += 100 )
                {
                    s.Add( { x - 8, -8, 0 }, { x + 8, 8, 200 } );
                    if ( props ) s.world->solids.back().brush = -1;
                    else s.world->solids.back().brush = 7;
                }
            } );
            if ( !y.ok ) { Check( false, "the wood bakes" ); return; }
            double worst = 0.0, least = 0.0, treble = 0.0, last = 0.0;
            for ( float x = -200; x <= 200; x += 4 )
            {
                const DirectPath p = y.At( { x, -80, 64 }, { 40, 314, 64 } );
                const double now = Reaches( p );
                if ( x > -200 ) worst = std::max( worst, std::fabs( now - last ) );
                last = now;
                least = std::min( least, now );
                treble = std::min( treble, Reaches( p, 2 ) );
            }
            Check( worst < 3.0 && least > -3.0 && treble > -5.0, Fmt( "a row of trunks (%s), steps 10 m away: %.1f dB a step of 10 cm at most, never under %.1f dB (treble %.1f)", props ? "map props" : "brushes", worst, least, treble ) );
        }
        // The map's own car and one a player put there.
        Yard mine( { { 0, -300, 64 } }, []( Scene& s ) { s.Add( { -90, -40, 0 }, { 90, 40, 60 } ); s.world->solids.back().thing = true; s.world->solids.back().brush = -1; } );
        Yard bare( { { 0, -300, 64 } }, []( Scene& ) {} );
        if ( !mine.ok || !bare.ok ) { Check( false, "the car parks bake" ); return; }
        std::vector<Vec3> hull;
        const Vec3 lo{ -90, -40, 0 }, hi{ 90, 40, 60 };
        auto quad = [ & ]( Vec3 a, Vec3 b, Vec3 c, Vec3 d ) { for ( const Vec3& v : { a, b, c, a, c, d } ) hull.push_back( v ); };
        quad( { lo.x, lo.y, lo.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, lo.y, lo.z } );
        quad( { lo.x, lo.y, hi.z }, { hi.x, lo.y, hi.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } );
        quad( { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z } );
        quad( { lo.x, hi.y, lo.z }, { lo.x, hi.y, hi.z }, { hi.x, hi.y, hi.z }, { hi.x, hi.y, lo.z } );
        quad( { lo.x, lo.y, lo.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, hi.z }, { lo.x, hi.y, lo.z } );
        quad( { hi.x, lo.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { hi.x, lo.y, hi.z } );
        bare.o.SetShape( "car", { hull }, 0 );
        bare.o.SetShapeObject( 1, "car", 0, geo::Transform::FromAngles( { 0, 0, 0 }, { 0, 0, 0 } ) );
        double apart = 0.0, most = 0.0;
        for ( float x = -60; x <= 60; x += 20 )
        {
            const DirectPath a = mine.At( { x, -200, 40 }, { 0, 150, 10 } ), b = bare.At( { x, -200, 40 }, { 0, 150, 10 } );
            if ( !a.bent || !b.bent ) { apart = 99.0; continue; }
            apart = std::max( apart, std::fabs( Db( a.bend[ 1 ] ) - Db( b.bend[ 1 ] ) ) );
            most = std::min( most, Db( a.bend[ 1 ] ) );
        }
        Check( apart < 1.0 && most > -6.5 && most < -2.0, Fmt( "a car of the map's and a player's: %.1f dB apart, %.1f dB at most", apart, most ) );
    }

    // Found by the review of beta15: what is thin stays thin when there is more of it.
    void TestThinThingsTogether()
    {
        std::puts( "two trunks in a row, a trunk against a house, a lamp post beside a car" );
        const auto trunk = []( Scene& s, float x, float y ) { s.Add( { x - 8, y - 8, 0 }, { x + 8, y + 8, 200 } ); s.world->solids.back().brush = 7; };
        const Vec3 you{ 0, 0, 64 }, step{ 560, 0, 64 };
        const Vec3 seed{ 0, -500, 64 };
        Yard one( { seed }, [ & ]( Scene& s ) { trunk( s, 40, 0 ); } );
        Yard two( { seed }, [ & ]( Scene& s ) { trunk( s, 40, 0 ); trunk( s, 520, 0 ); } );
        Yard wall( { seed }, [ & ]( Scene& s ) { trunk( s, 280, 0 ); s.Add( { -300, 20, 0 }, { 900, 300, 200 } ); } );
        Yard house( { seed }, []( Scene& s ) { s.Add( { 200, -200, 0 }, { 360, 200, 200 } ); } );
        if ( !one.ok || !two.ok || !wall.ok || !house.ok ) { Check( false, "the yards bake" ); return; }
        const double a = Reaches( one.At( you, step ) ), b = Reaches( two.At( you, step ) ), c = Reaches( wall.At( you, step ) ), d = Reaches( house.At( you, step ) );
        Check( a > -3.0 && b > -4.0 && c > -4.0 && d < -15.0, Fmt( "steps 14 m off: behind a trunk %.1f dB, behind two in a row %.1f, behind one against a house's wall %.1f (behind a house %.1f)", a, b, c, d ) );

        // A fence 2 m long at 45 degrees (a row of small posts), a house behind seven posts, two mounds 0.8 m broad.
        Yard fence( { seed }, []( Scene& s ) { for ( int i = 0; i < 9; i++ ) { const float at = -28.0f + 7.0f * float( i ); s.Add( { 276 + at, at - 4, 0 }, { 284 + at, at + 4, 200 } ); s.world->solids.back().brush = 7; } } );
        Yard posts( { seed }, []( Scene& s ) { for ( int i = 0; i < 7; i++ ) s.Add( { 40.0f + 30.0f * float( i ), -3, 0 }, { 46.0f + 30.0f * float( i ), 3, 200 } ); s.Add( { 260, -200, 0 }, { 360, 200, 200 } ); } );
        Yard mounds( { seed }, []( Scene& s )
        {
            std::vector<Vec3> mins, maxs;
            for ( const float x : { 40.0f, 520.0f } )
            {
                s.world->terrain.AddPolygon( { { x - 20, -16, 0 }, { x, -16, 100 }, { x, 16, 100 }, { x - 20, 16, 0 } }, 0 );
                s.world->terrain.AddPolygon( { { x, -16, 100 }, { x + 20, -16, 0 }, { x + 20, 16, 0 }, { x, 16, 100 } }, 0 );
            }
            for ( const auto& t : s.world->terrain.triangles )
            {
                Vec3 lo{ 1e9f, 1e9f, 1e9f }, hi{ -1e9f, -1e9f, -1e9f };
                for ( int k = 0; k < 3; k++ )
                {
                    const Vec3 v = s.world->terrain.vertices[ size_t( t[ size_t( k ) ] ) ];
                    lo = { std::min( lo.x, v.x ), std::min( lo.y, v.y ), std::min( lo.z, v.z ) };
                    hi = { std::max( hi.x, v.x ), std::max( hi.y, v.y ), std::max( hi.z, v.z ) };
                }
                mins.push_back( lo ); maxs.push_back( hi );
            }
            s.world->terrainBvh.Build( mins, maxs );
        } );
        if ( !fence.ok || !posts.ok || !mounds.ok ) { Check( false, "the other yards bake" ); return; }
        const DirectPath hill = mounds.At( you, step );
        Yard board( { seed }, []( Scene& s ) { s.Add( { 276, -31, 0 }, { 284, 31, 200 } ); s.world->solids.back().brush = 7; } );
        const double square = Reaches( board.At( you, step ) ), e = Reaches( fence.At( you, step ) ), f = Reaches( posts.At( you, step ) ), g = Reaches( hill );
        Check( board.ok && e > square - 3.5 && f < -15.0 && hill.occlusion < 0.5f && g > -4.0, Fmt( "behind a fence 2 m long at an angle %.1f dB (square on and as broad from here %.1f), behind seven posts and a house %.1f, behind two mounds %.1f", e, square, f, g ) );

        // The car of the test above, with and without a lamp post in line with it.
        const auto car = []( Scene& s ) { s.Add( { -90, -40, 0 }, { 90, 40, 60 } ); s.world->solids.back().thing = true; s.world->solids.back().brush = -1; };
        Yard alone( { { 0, -300, 64 } }, car );
        Yard post( { { 0, -300, 64 } }, [ & ]( Scene& s ) { car( s ); s.Add( { -4, 56, 0 }, { 4, 64, 200 } ); s.world->solids.back().brush = -1; } );
        if ( !alone.ok || !post.ok ) { Check( false, "the car parks bake" ); return; }
        double apart = 0.0, jump = 0.0, last = 0.0;
        for ( float x = -60; x <= 60; x += 4 )
        {
            const double with = Reaches( post.At( { x, -200, 40 }, { 0, 150, 10 } ) ), without = Reaches( alone.At( { x, -200, 40 }, { 0, 150, 10 } ) );
            apart = std::max( apart, std::fabs( with - without ) );
            if ( x > -60 ) jump = std::max( jump, std::fabs( with - last ) );
            last = with;
        }
        Check( apart < 3.0 && jump < 3.0, Fmt( "behind a car, a lamp post in line with it takes %.1f dB more at most, %.1f dB a step of 10 cm", apart, jump ) );
    }

    // A wall so long that no way round it is found, in one and the same yard.
    void TestNoWayRound()
    {
        std::puts( "no way round found in your own room" );
        Yard y( { { 0, -500, 64 } }, []( Scene& s )
        {
            for ( const AcousticMaterial& m : blocktests::AddonMaterials() ) if ( m.name == "concrete" ) s.materials[ 0 ] = m;
            s.Add( { -1400, -4, 0 }, { 1000, 4, 890 } );
        } );
        if ( !y.ok ) { Check( false, "the yard bakes" ); return; }
        const Vec3 you{ 0, -60, 64 }, there{ 0, 60, 64 };
        // (The bake makes two rooms of this yard. A landing it counts to the room below is too small to have
        // such a long way round, so here both sides are made one.)
        const DirectPath apart = y.At( you, there );
        const int room = y.m->RegionAt( you );
        for ( int z = 0; z < y.m->nz; z++ )
            for ( int at = 0; at < y.m->ny; at++ )
                for ( int x = 0; x < y.m->nx; x++ ) if ( y.m->VoxelRegion( x, at, z ) ) y.m->SetVoxelRegion( x, at, z, uint16_t( room + 1 ) );
        const DirectPath step = y.At( you, there ), gun = y.At( you, there, 140 );
        const bool same = y.m->RegionAt( you ) >= 0 && y.m->RegionAt( you ) == y.m->RegionAt( there );
        const double low = Db( step.bend[ 0 ] ), mid = Db( step.bend[ 1 ] ), high = Db( step.bend[ 2 ] );
        Check( same && !apart.bent && Db( apart.transmission[ 1 ] ) < -45.0 && Db( step.transmission[ 1 ] ) < -45.0 && step.bent && std::fabs( step.bendLength - 1120.0f ) < 1.0f && std::fabs( low + 18.0 ) < 0.1 && std::fabs( mid + 23.0 ) < 0.1 && std::fabs( high + 28.0 ) < 0.1 && std::fabs( Db( gun.bend[ 1 ] ) + 11.5 ) < 0.1,
            Fmt( "%s: a step behind the wall %.1f / %.1f / %.1f dB, a gun %.1f", same ? "one room" : "two rooms", low, mid, high, Db( gun.bend[ 1 ] ) ) );
        // Shut in by things players built there is no way round: nothing made up.
        Yard box( { { 0, -500, 64 } }, []( Scene& ) {} );
        if ( !box.ok ) { Check( false, "the empty yard bakes" ); return; }
        const auto slab = [ & ]( int key, Vec3 lo, Vec3 hi )
        {
            std::vector<Vec3> hull;
            for ( int c = 0; c < 6; c++ )
            {
                const int axis = c / 2, u = ( axis + 1 ) % 3, v = ( axis + 2 ) % 3;
                const auto at = [ & ]( bool pu, bool pv )
                {
                    const float l[ 3 ] = { lo.x, lo.y, lo.z }, h[ 3 ] = { hi.x, hi.y, hi.z };
                    float p[ 3 ];
                    p[ axis ] = c % 2 ? h[ axis ] : l[ axis ]; p[ u ] = pu ? h[ u ] : l[ u ]; p[ v ] = pv ? h[ v ] : l[ v ];
                    return Vec3{ p[ 0 ], p[ 1 ], p[ 2 ] };
                };
                const Vec3 q[ 4 ] = { at( false, false ), at( true, false ), at( true, true ), at( false, true ) };
                for ( int k : { 0, 1, 2, 0, 2, 3 } ) hull.push_back( q[ c % 2 ? k : ( 4 - k ) % 4 ] );
            }
            const std::string name = "slab" + std::to_string( key );
            box.o.SetShape( name, { hull }, 0 );
            box.o.SetShapeObject( key, name, 0, geo::Transform::FromAngles( { 0, 0, 0 }, { 0, 0, 0 } ) );
        };
        slab( 1, { -80, -80, 1 }, { -72, 80, 120 } );
        slab( 2, { 72, -80, 1 }, { 80, 80, 120 } );
        slab( 3, { -80, -80, 1 }, { 80, -72, 120 } );
        slab( 4, { -80, 72, 1 }, { 80, 80, 120 } );
        slab( 5, { -80, -80, 112 }, { 80, 80, 120 } );
        const DirectPath in = box.At( { 0, 0, 64 }, { 0, 400, 64 } );
        Check( in.occlusion < 0.01f && !in.bent, Fmt( "shut in a bunker of props: no way round made up (%.0f %% in view)", 100.0 * in.occlusion ) );
    }

    // A joint the bake cut across a trench: a bend there comes in bit by bit.
    void TestJointInTheOpen()
    {
        std::puts( "a joint inside one space, out in the open" );
        double at19 = 0.0, at21 = 0.0, at45 = 0.0, wall45 = 0.0, jump = 0.0;
        for ( const bool joint : { true, false } )
        {
            SoundMap m;
            m.voxel = 24.0f;
            m.regions.resize( 2 );
            for ( int i = 0; i < 2; i++ ) { m.regions[ size_t( i ) ].skyFraction = 0.5f; m.regions[ size_t( i ) ].space = joint ? 0 : i; m.regions[ size_t( i ) ].surface = 100.0f; }
            Portal p;
            p.a = 0; p.b = 1;
            p.center = { 0, 0, 64 };
            p.normal = { 1, 0, 0 }; p.axisU = { 0, 1, 0 }; p.axisV = { 0, 0, 1 };
            p.width = 118; p.height = 118; p.area = 9.0f;
            m.portals.push_back( p );
            Propagator rooms( m );
            rooms.farCorners = 1.0f;
            double last = 0.0;
            for ( int i = 2; i <= 90; i++ )
            {
                const float off = 51.0f + 200.0f * std::tan( 0.25f * float( i ) * 3.14159265f / 180.0f );
                float in[ 3 ], out[ 3 ];
                rooms.TurnLoss( 0, { -200, -off, 64 }, { 200, -off, 64 }, in, out );
                const double now = in[ 1 ] + out[ 1 ];
                if ( joint )
                {
                    if ( i == 38 ) at19 = now;
                    if ( i == 42 ) at21 = now;
                    if ( i == 90 ) at45 = now;
                    jump = std::max( jump, std::fabs( now - last ) );
                }
                else if ( i == 90 ) wall45 = now;
                last = now;
            }
        }
        Check( at19 == 0.0 && at21 < 1.5 && jump < 1.0 && at45 > 8.0 && std::fabs( at45 - wall45 ) < 0.01, Fmt( "%.1f dB at 19 degrees, %.1f at 21, %.1f at 45 (a real opening's edge %.1f), %.2f dB per half degree at most", at19, at21, at45, wall45, jump ) );
    }

    // What made sounds jump on real maps: two corners close together (each hardly off the line between its
    // neighbours), a porch that is another room at the corner, and a railing, broad but thin.
    void TestSteadyRoundCorners()
    {
        std::puts( "round a corner that has a pipe on it, past a porch, behind a railing" );
        Yard y( { { 0, -500, 64 } }, []( Scene& s )
        {
            // A house with a drainpipe on one corner and a porch on two posts along its side.
            s.Add( { -250, -200, 0 }, { 250, 200, 300 } );
            s.Add( { 250, -208, 0 }, { 258, -200, 300 } );
            s.Add( { -400, -200, 128 }, { -250, 200, 136 } );
            s.Add( { -400, -200, 0 }, { -392, -192, 128 } );
            s.Add( { -400, 192, 0 }, { -392, 200, 128 } );
            // A railing 10 m long: a beam 5 cm thick on thin posts.
            s.Add( { 500, 600, 62 }, { 900, 604, 64 } );
            for ( float x : { 500.0f, 700.0f, 896.0f } ) s.Add( { x, 600, 0 }, { x + 4, 604, 62 } );
        } );
        if ( !y.ok ) { Check( false, "the house bakes" ); return; }
        const struct { const char* where; Vec3 from, to, sound; } walks[] = {
            { "round the corner with the pipe", { 420, -300, 64 }, { 0, -300, 64 }, { 330, 260, 64 } },
            { "round the porch", { -480, -300, 64 }, { 0, -300, 64 }, { -330, 300, 64 } } };
        for ( const auto& walk : walks )
        {
            Occlusion::BendHold hold;
            double worst = 0.0, last = 1.0, rise = 0.0, low = 0.0;
            const Vec3 way = walk.to - walk.from;
            const int steps = int( std::sqrt( Dot( way, way ) ) / 4.0f );
            for ( int i = 0; i <= steps; i++ )
            {
                const double now = Reaches( y.o.ComputeHold( walk.from + way * ( float( i ) / float( steps ) ), walk.sound, hold, i % 4 == 0 || !hold.has ) );
                if ( last < 1.0 ) worst = std::max( worst, std::fabs( now - last ) );
                low = std::min( low, now );
                rise = std::max( rise, now - low );
                last = now;
            }
            Check( worst < 3.0 && rise < 3.0 && last < -14.0, Fmt( "%s: %.1f dB a step of 10 cm at most, down to %.1f dB, never more than %.1f back up", walk.where, worst, last, rise ) );
        }
        const double rail = Reaches( y.At( { 700, 560, 63 }, { 720, 1000, 63 } ) );
        Check( rail > -2.0, Fmt( "a railing's beam right between you and a sound: %.1f dB", rail ) );
    }

    // Between rooms: a house with its door open, you and the sound in and round it.
    void TestThroughTheDoor()
    {
        std::puts( "in and out of a house" );
        Scene s = reviewtests::HouseOutside();
        for ( geo::ConvexSolid& solid : s.world->solids ) if ( solid.mins.z >= 1200.0f ) solid.surface = 1;   // open to the sky
        SoundMap m;
        if ( !s.Bake( m, { { 0, 0, 64 }, { 0, -900, 64 } } ) ) { Check( false, "the house bakes" ); return; }
        Occlusion o( 4 );
        OcclusionSettings set;
        for ( float& f : set.floor ) f = 0.0f;
        o.SetWorld( s.world, s.materials );
        Propagator rooms( m );
        auto loss = [ & ]( Vec3 you, Vec3 sound, float far1, int level = 75, int budget = 1 << 30 )
        {
            set.farCorners = rooms.farCorners = far1;
            o.SetSettings( set );
            const Propagation p = o.Travel( rooms, you, sound, nullptr, level, budget );
            std::array<float, 3> out{ 99, 99, 99 };
            if ( p.wayCount ) for ( int b = 0; b < 3; b++ ) out[ size_t( b ) ] = p.ways[ 0 ].loss[ b ];
            return out;
        };
        const int yard = m.RegionAt( { 0, -900, 64 } ), room = m.RegionAt( { 0, 0, 64 } );
        if ( yard < 0 || room < 0 || rooms.Outdoors( yard ) < 0.5f || rooms.Outdoors( room ) > 0.0f ) { Check( false, "the yard is outside, the house isn't" ); return; }
        const Vec3 talks{ 0, -90, 64 };
        double off = 0.0, jump = 0.0, last = 0.0;
        for ( int i = 0; i <= 30; i++ )
        {
            const Vec3 at{ 4.0f * float( i ), -260, 64 };
            const auto now = loss( at, talks, 1.0f ), was = loss( at, talks, 0.0f );
            for ( int b = 0; b < 3; b++ ) off = std::max( off, double( std::fabs( now[ size_t( b ) ] - was[ size_t( b ) ] ) ) );
            if ( i ) jump = std::max( jump, std::fabs( double( now[ 1 ] ) - last ) );
            last = now[ 1 ];
        }
        Check( off < 0.5 && jump < 2.0, Fmt( "from before the open door to 3 m beside it: as until now (%.1f dB apart), %.1f dB a step at most", off, jump ) );
        // Behind the house: round two of its corners and in by the door.
        const Vec3 behind{ 0, 600, 64 };
        const auto now = loss( behind, talks, 1.0f ), was = loss( behind, talks, 0.0f ), gun = loss( behind, talks, 1.0f, 140 ), busy = loss( behind, talks, 1.0f, 75, 0 );
        Check( now[ 1 ] - was[ 1 ] > 8.0f && now[ 0 ] < was[ 0 ] + 18.1f && now[ 1 ] < was[ 1 ] + 23.1f && now[ 2 ] < was[ 2 ] + 28.1f && gun[ 1 ] < now[ 1 ] - 8.0f,
            Fmt( "behind the house: %.0f / %.0f / %.0f dB (until now %.0f / %.0f / %.0f), a gun %.0f / %.0f / %.0f", now[ 0 ], now[ 1 ], now[ 2 ], was[ 0 ], was[ 1 ], was[ 2 ], gun[ 0 ], gun[ 1 ], gun[ 2 ] ) );
        // (It can't know how the way turns at the door: a square turn there, 4 dB of the middle, where it is 7.)
        Check( std::fabs( busy[ 0 ] - now[ 0 ] ) < 3.5f && std::fabs( busy[ 1 ] - now[ 1 ] ) < 3.5f && std::fabs( busy[ 2 ] - now[ 2 ] ) < 3.5f, Fmt( "with no time to look for the way it starts at %.0f / %.0f / %.0f dB", busy[ 0 ], busy[ 1 ], busy[ 2 ] ) );
    }

    // In the engine: someone walks about on the roof of a bus shelter, you stand under it.
    void TestOnTheShelter()
    {
      std::puts( "steps on a shelter's roof and on a footbridge, in the engine" );
      for ( const bool bridge : { false, true } )
      {
        Yard y( { { 0, -500, 64 } }, [ & ]( Scene& s )
        {
            for ( const AcousticMaterial& m : blocktests::AddonMaterials() ) if ( m.name == "concrete" ) { s.materials[ 0 ] = m; std::fill( s.materials[ 0 ].absorption, s.materials[ 0 ].absorption + 3, 0.1f ); }
            // (Under the bridge you are in the yard's own room, under the shelter in one of its own.)
            if ( bridge ) { s.Add( { -500, -80, 128 }, { 500, 80, 144 } ); return; }
            s.Add( { -150, -150, 128 }, { 150, 150, 144 } );
            s.Add( { -150, -150, 0 }, { -134, -134, 128 } );
            s.Add( { 134, 134, 0 }, { 150, 150, 128 } );
        } );
        EngineRig rig;
        if ( !y.ok || !rig.Start() ) { Check( false, "the shelter bakes, the engine starts" ); return; }
        rig.Use( y.s, y.m );
        double low[ 2 ], view = 0.0;
        for ( int k = 0; k < 3; k++ )
        {
            y.set.walls = k != 1;
            rig.engine.GetOcclusion()->SetSettings( y.set );
            ListenerState l;
            l.position = { 0, 0, 64 };
            rig.engine.SetListener( l );
            PlayParams p;
            p.sound = rig.noise;
            p.position = k == 2 ? Vec3{ 82, 0, 64 } : Vec3{ 0, 0, 146 };
            p.loop = true;
            p.flags |= SOUND_CONTACT;
            for ( int i = 0; i < 4; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 30 ) ); }
            const VoiceHandle h = rig.engine.Play( p );
            for ( int i = 0; i < 30; i++ ) { rig.Render( 0.05f ); std::this_thread::sleep_for( std::chrono::milliseconds( 10 ) ); }
            ( k == 2 ? view : low[ k ] ) = BandDb( rig.Render( 1.0f ), 150.0f ).Both();
            rig.engine.Stop( h, 0.0f );
            rig.Render( 1.0f );
        }
        const int here = y.m->RegionAt( { 0, 0, 64 } ), yard = y.m->RegionAt( { 0, -500, 64 } );
        const bool own = here >= 0 && yard >= 0 && y.m->regions[ size_t( here ) ].space == y.m->regions[ size_t( yard ) ].space;
        // The thump by itself: the same slab, so about as loud through either.
        const double thump = 10.0 * std::log10( std::max( 1e-9, std::pow( 10.0, 0.1 * ( low[ 0 ] - view ) ) - std::pow( 10.0, 0.1 * ( low[ 1 ] - view ) ) ) );
        Check( thump > -29.0 && thump < -22.0 && low[ 0 ] < view - 6.0 && own == bridge, Fmt( "%s (%s room): its bass %.1f dB of what it is beside you, %.1f of that through it, %.1f without", bridge ? "a footbridge" : "a roof", own ? "the yard's own" : "another", low[ 0 ] - view, thump, low[ 1 ] - view ) );
        rig.engine.Shutdown();
      }
    }

    // "outside <bsp> [voxel]": a real map. People 1.6 m over the ground outside and sounds 10 to 40 m off:
    // what stands between takes now and until beta14, what that costs, and how much it steps as you walk.
    int MapMode( const std::string& path, float voxel )
    {
        geo::Bsp bsp;
        auto world = std::make_shared<geo::World>();
        BakeInput in;
        if ( !bakeprocess::LoadWorld( path, bsp, *world, in.materials, in.seeds ) ) return 1;
        in.world = world.get();
        in.settings.voxel = voxel;
        auto m = std::make_shared<SoundMap>();
        std::string error;
        if ( !soundmap::Bake( in, *m, error ) ) { std::printf( "bake failed: %s\n", error.c_str() ); return 1; }
        const std::vector<float> open = soundmap::OutdoorPlaces( *m );
        int outside = 0, partly = 0;
        std::vector<int> rooms;
        for ( size_t r = 0; r < open.size(); r++ )
        {
            outside += open[ r ] >= 1.0f;
            partly += open[ r ] > 0.0f && open[ r ] < 1.0f;
            if ( open[ r ] > 0.5f && m->regions[ r ].volume > 200.0f ) rooms.push_back( int( r ) );
        }
        std::printf( "%s: %zu rooms, %d outside, %d partly\n", path.substr( path.find_last_of( "/\\" ) + 1 ).c_str(), m->regions.size(), outside, partly );
        if ( rooms.empty() ) return 0;
        Occlusion o( 4 );
        OcclusionSettings set;
        for ( float& f : set.floor ) f = 0.0f;
        set.walls = true;
        o.SetWorld( world, in.materials );
        o.SetSoundMap( m );
        uint32_t seed = 12345;
        const auto random = [ & ]( float lo, float hi ) { seed = seed * 1664525u + 1013904223u; return lo + ( hi - lo ) * float( seed >> 8 ) / 16777216.0f; };
        const auto stand = [ & ]( Vec3 p, Vec3& out )
        {
            if ( m->RegionAt( p, 0 ) < 0 ) return false;
            const float t = world->FirstHit( p, p - Vec3{ 0, 0, 2000 } );
            out = p - Vec3{ 0, 0, 2000.0f * t - 64.0f };
            const int r = m->RegionAt( out, 0 );
            return t < 1.0f && r >= 0 && open[ size_t( r ) ] > 0.5f && !world->InsideBlockingSolid( out );
        };
        struct Pair { Vec3 you, sound; };
        std::vector<Pair> pairs;
        for ( int tries = 0; tries < 200000 && pairs.size() < 1500; tries++ )
        {
            const Region& g = m->regions[ size_t( rooms[ size_t( random( 0.0f, float( rooms.size() ) - 0.01f ) ) ] ) ];
            Pair p;
            if ( !stand( { random( g.mins.x, g.maxs.x ), random( g.mins.y, g.maxs.y ), random( g.mins.z, g.maxs.z ) }, p.you ) ) continue;
            const float way = random( 0.0f, 6.2832f ), far1 = random( 400.0f, 1600.0f );
            if ( stand( p.you + Vec3{ far1 * std::cos( way ), far1 * std::sin( way ), 100.0f }, p.sound ) && m->RegionAt( p.you, 0 ) == m->RegionAt( p.sound, 0 ) ) pairs.push_back( p );
        }
        double us[ 2 ] = { 0, 0 };
        std::vector<double> loss[ 2 ];
        std::vector<Pair> hidden;
        int found = 0;
        for ( int k = 0; k < 2; k++ )
        {
            set.farCorners = float( k );
            o.SetSettings( set );
            for ( const Pair& p : pairs )
            {
                const auto t0 = std::chrono::steady_clock::now();
                const DirectPath d = o.Compute( p.you, p.sound );
                const double took = std::chrono::duration<double, std::micro>( std::chrono::steady_clock::now() - t0 ).count();
                if ( d.occlusion > 0.0f ) continue;
                us[ k ] += took;
                loss[ k ].push_back( Reaches( d ) );
                if ( k == 0 ) { hidden.push_back( p ); found += d.bent; }
            }
            std::sort( loss[ k ].begin(), loss[ k ].end() );
        }
        const size_t n = loss[ 0 ].size();
        if ( n == 0 ) { std::printf( "    %zu pairs, all in plain view\n", pairs.size() ); return 0; }
        std::printf( "    %zu pairs, %zu hidden (a way round for %d): middle %.0f dB (%.0f to %.0f), until beta14 %.0f (%.0f to %.0f); %.0f us each, %.0f\n", pairs.size(), n, found,
            loss[ 1 ][ n / 2 ], loss[ 1 ][ n / 10 ], loss[ 1 ][ n * 9 / 10 ], loss[ 0 ][ n / 2 ], loss[ 0 ][ n / 10 ], loss[ 0 ][ n * 9 / 10 ], us[ 1 ] / double( n ), us[ 0 ] / double( n ) );
        // Walks of 5 m sideways from where something hid the sound, with what was held (as the worker does).
        for ( int k = 0; k < 2; k++ )
        {
            set.farCorners = float( k );
            o.SetSettings( set );
            int steps = 0, big = 0, walksDone = 0;
            double worst = 0.0;
            Pair at;
            for ( size_t i = 0; i < hidden.size() && walksDone < 60; i += std::max<size_t>( 1, hidden.size() / 60 ) )
            {
                const Vec3 d = hidden[ i ].sound - hidden[ i ].you;
                const Vec3 side = Vec3{ -d.y, d.x, 0.0f } * ( 1.0f / std::max( 1.0f, std::sqrt( d.x * d.x + d.y * d.y ) ) );
                Occlusion::BendHold hold;
                double last = 1.0;
                walksDone++;
                for ( int j = 0; j < 50; j++ )
                {
                    const Vec3 you = hidden[ i ].you + side * ( 4.0f * float( j ) );
                    if ( world->InsideBlockingSolid( you ) ) break;
                    // (From another room it comes by the ways through the openings.)
                    if ( m->RegionAt( you ) != m->RegionAt( hidden[ i ].sound ) ) { last = 1.0; continue; }
                    const double now = Reaches( o.ComputeHold( you, hidden[ i ].sound, hold, j % 4 == 0 ) );
                    if ( last < 1.0 ) { steps++; big += std::fabs( now - last ) > 6.0; if ( std::fabs( now - last ) > worst ) { worst = std::fabs( now - last ); at = { you, hidden[ i ].sound }; } }
                    last = now;
                }
            }
            std::printf( "    %s: %d of %d steps of 10 cm change it by over 6 dB, %.1f at most (you %.0f %.0f %.0f, sound %.0f %.0f %.0f)\n", k ? "now" : "until beta14", big, steps, worst, at.you.x, at.you.y, at.you.z, at.sound.x, at.sound.y, at.sound.z );
        }
        return 0;
    }

    void All()
    {
        TestBehindBuildings();
        TestTreesAndCars();
        TestThinThingsTogether();
        TestNoWayRound();
        TestJointInTheOpen();
        TestThroughTheDoor();
        TestOnTheShelter();
        TestSteadyRoundCorners();
    }
}
