// beta15: walls that block like real ones, and steps on the floor above (occlusion.h, WallPasses;
// wall_sound.h; docs/BETA14_PLAN.md, A). Included by soundmap_tests.cpp.

namespace blocktests
{
    double LossDb( float amplitude ) { return -20.0 * std::log10( std::max( 1e-9f, amplitude ) ); }

    // The materials as the addon hands them over (cl_materials.lua, M.list and M.WALLS).
    std::vector<AcousticMaterial> AddonMaterials()
    {
        std::ifstream file( std::string( PBS_ADDON_LUA_DIR ) + "/client/cl_materials.lua", std::ios::binary );
        std::vector<AcousticMaterial> out;
        std::string line;
        auto numbers = []( const std::string& text, const char* key, float* to, int count )
        {
            size_t at = text.find( key );
            if ( at == std::string::npos ) return false;
            at = text.find( '=', at ) + 1;
            for ( int i = 0; i < count; i++ )
            {
                at = text.find_first_of( "0123456789", at );
                if ( at == std::string::npos ) return false;
                char* end = nullptr;
                to[ i ] = std::strtof( text.c_str() + at, &end );
                at = size_t( end - text.c_str() );
            }
            return true;
        };
        bool walls = false;
        while ( std::getline( file, line ) )
        {
            const size_t name = line.find( "{ name = \"" );
            if ( name != std::string::npos )
            {
                AcousticMaterial m;
                m.name = line.substr( name + 10, line.find( '"', name + 10 ) - name - 10 );
                if ( !numbers( line, "transmission", m.transmission, 3 ) || !numbers( line, "reference", &m.referenceMetres, 1 ) ) return {};
                m.open = line.find( "open = true" ) != std::string::npos;
                out.push_back( m );
            }
            if ( line.rfind( "M.WALLS", 0 ) == 0 ) walls = true;
            else if ( walls && line.rfind( "}", 0 ) == 0 ) walls = false;
            else if ( walls )
            {
                const size_t from = line.find_first_not_of( " \t" ), to = line.find_first_of( " =", from );
                AcousticMaterial* m = nullptr;
                for ( AcousticMaterial& a : out ) if ( a.name == line.substr( from, to - from ) ) m = &a;
                if ( !m || !numbers( line, "most", &m->most, 1 ) || !numbers( line, "density", &m->density, 1 ) ) return {};
                if ( !numbers( line, "quiet", m->quiet, 3 ) ) std::copy( m->transmission, m->transmission + 3, m->quiet );
                m->skin = line.find( "skin = true" ) != std::string::npos;
            }
        }
        return out;
    }

    // What gets through `units` of a material, by the occlusion as the game asks it.
    struct Wall
    {
        Scene s;
        Occlusion o{ 4 };
        OcclusionSettings set;
        Wall( const AcousticMaterial& m, float units, bool map = true )
        {
            s.materials[ 0 ] = m;
            s.Add( { 100, -500, -500 }, { 100 + units, 500, 500 } );
            s.Finish();
            set.walls = true;
            set.bending = false;
            for ( float& f : set.floor ) f = 0.0f;
            o.SetWorld( s.world, s.materials );
            if ( map ) o.SetSoundMap( std::make_shared<SoundMap>() );
            o.SetSettings( set );
        }
        DirectPath At( int level ) { return o.Compute( { 0, 0, 0 }, { 300, 0, 0 }, 0, level ); }
    };

    void TestRealWalls()
    {
        std::puts( "walls take from speech what real ones do, from a gun what they did" );
        const std::vector<AcousticMaterial> all = AddonMaterials();
        auto named = [ & ]( const char* name ) { for ( const AcousticMaterial& m : all ) if ( m.name == name ) return m; return AcousticMaterial{}; };
        Check( all.size() >= 18 && named( "brick" ).quiet[ 0 ] > 0.0f && named( "water" ).quiet[ 0 ] < 0.0f, Fmt( "the addon's materials are read (%zu)", all.size() ) );
        // Fixed numbers, worked out by hand and not from the table.
        const struct { const char* name; float metres; double gun[ 3 ], voice[ 3 ]; } rows[] = {
            { "brick", 0.20f, { 18.2, 18.2, 18.2 }, { 37.0, 52.0, 58.0 } }, { "metal", 0.005f, { 7.0, 16.0, 20.0 }, { 32.0, 38.0, 44.9 } },
            { "concrete", 0.20f, { 18.2, 27.0, 30.0 }, { 36.5, 54.0, 60.0 } }, { "wood", 0.03f, { 9.0, 16.0, 20.5 }, { 20.6, 34.6, 43.5 } } };
        for ( const auto& row : rows )
        {
            Wall w( named( row.name ), row.metres / kMetresPerUnit );
            const DirectPath gun = w.At( 140 ), voice = w.At( 75 ), truck = w.At( 100 );
            bool ok = true;
            for ( int b = 0; b < 3; b++ )
            {
                // Level 100 is 25 / 65 of the way from speech to a gun.
                const double want = row.voice[ b ] + ( row.gun[ b ] - row.voice[ b ] ) * 25.0 / 65.0;
                ok = ok && std::fabs( LossDb( gun.transmission[ b ] ) - row.gun[ b ] ) < 0.3 && std::fabs( LossDb( voice.transmission[ b ] ) - row.voice[ b ] ) < 0.3 && std::fabs( LossDb( truck.transmission[ b ] ) - want ) < 0.4;
            }
            Check( ok, Fmt( "%.1f cm of %s: a gun loses %.0f / %.0f / %.0f dB, a voice %.0f / %.0f / %.0f", row.metres * 100.0f, row.name, LossDb( gun.transmission[ 0 ] ), LossDb( gun.transmission[ 1 ] ), LossDb( gun.transmission[ 2 ] ),
                LossDb( voice.transmission[ 0 ] ), LossDb( voice.transmission[ 1 ] ), LossDb( voice.transmission[ 2 ] ) ) );
        }
        // Any material, any thickness: a gun as before, nothing louder than before.
        double off = 0.0, louder = 0.0;
        for ( const AcousticMaterial& m : all )
            for ( float units : { 1.0f, 2.0f, 4.0f, 8.0f, 16.0f } )
            {
                Wall w( m, units );
                float before[ 3 ];
                MaterialTransmission( m, UnitsToMetres( units ), before );
                const DirectPath gun = w.At( 140 ), voice = w.At( 75 );
                for ( int b = 0; b < 3; b++ )
                {
                    if ( before[ b ] < 1e-6f ) continue;
                    off = std::max( off, std::fabs( LossDb( gun.transmission[ b ] ) - LossDb( before[ b ] ) ) );
                    louder = std::max( louder, LossDb( before[ b ] ) - LossDb( voice.transmission[ b ] ) );
                }
            }
        Check( off < 0.1 && louder < 0.1, Fmt( "every material from 1 to 16 units: a gun within %.2f dB of before, a voice at most %.2f dB louder", off, louder ) );
        // Only with what makes up for it: a sound map, and floors that carry steps.
        const AcousticMaterial concrete = named( "concrete" );
        const float units = 0.2f / kMetresPerUnit;
        Wall bare( concrete, units, false ), mute( concrete, units ), shut( concrete, units );
        mute.set.walls = false;
        mute.o.SetSettings( mute.set );
        shut.set.blocks = false;
        shut.o.SetSettings( shut.set );
        const double none = LossDb( bare.At( 75 ).transmission[ 1 ] ), silent = LossDb( mute.At( 75 ).transmission[ 1 ] ), old = LossDb( shut.At( 75 ).transmission[ 1 ] );
        Check( std::fabs( none - 27.0 ) < 0.1 && std::fabs( silent - 27.0 ) < 0.1 && std::fabs( old - 27.0 ) < 0.1, Fmt( "without a sound map %.1f dB, with wall sound off %.1f, with the setting off %.1f (27.0 as before)", none, silent, old ) );
        // "Through walls": above 1 it divides a voice's loss, under 1 it takes more.
        double at[ 3 ];
        const float through[ 3 ] = { 2.0f, 0.5f, 0.0f };
        for ( int i = 0; i < 3; i++ )
        {
            Wall w( concrete, units );
            w.set.through = through[ i ];
            w.o.SetSettings( w.set );
            at[ i ] = LossDb( w.At( 75 ).transmission[ 1 ] );
        }
        Check( std::fabs( at[ 0 ] - 27.0 ) < 0.1 && std::fabs( at[ 1 ] - 60.0 ) < 0.1 && at[ 2 ] > 150.0, Fmt( "\"Through walls\" at 2, half and 0: a voice loses %.0f, %.0f and %.0f dB of 54", at[ 0 ], at[ 1 ], at[ 2 ] ) );
    }

    // Two houses in a yard: in the first your room (x 0..400) and a long one beside it (416..1200), one
    // floor over both; in the second, 10 m further, a floor at the same height.
    void TestStepsUpstairs()
    {
        std::puts( "someone walks about on the floor above" );
        Scene s( 0.07f );
        for ( const AcousticMaterial& m : AddonMaterials() ) if ( m.name == "concrete" ) { s.materials[ 0 ] = m; std::fill( s.materials[ 0 ].absorption, s.materials[ 0 ].absorption + 3, 0.07f ); }
        s.Shell( { 0, 0, 0 }, { 1200, 400, 304 } );
        s.Add( { 0, 0, 144 }, { 1200, 400, 160 } );
        s.Add( { 400, 0, 0 }, { 416, 400, 144 } );
        s.Shell( { 1610, 0, 0 }, { 2010, 400, 304 } );
        s.Add( { 1610, 0, 144 }, { 2010, 400, 160 } );
        const float ground = -16.0f, top = 700.0f;
        s.Add( { -500, -500, ground - 16 }, { 2500, 900, ground } );
        s.Add( { -500, -500, top }, { 2500, 900, top + 16 }, 1 );
        s.Add( { -516, -500, ground }, { -500, 900, top }, 1 );
        s.Add( { 2500, -500, ground }, { 2516, 900, top }, 1 );
        s.Add( { -500, -516, ground }, { 2500, -500, top }, 1 );
        s.Add( { -500, 900, ground }, { 2500, 916, top }, 1 );
        SoundMap m;
        const Vec3 you{ 370, 330, 64 };
        if ( !s.Bake( m, { you, { 800, 200, 64 }, { 600, 200, 224 }, { 1800, 200, 64 }, { 1800, 200, 224 }, { -200, 200, 64 } } ) ) { Check( false, "the houses bake" ); return; }
        const auto clear = [ & ]( Vec3 a, Vec3 b ) { return s.world->FirstHit( a, b ) >= 0.999f; };
        const auto solid = [ & ]( Vec3 p ) { return s.world->InsideBlockingSolid( p ); };
        std::vector<walls::Ray> rays;
        walls::Look( *s.world, s.materials, m, you, walltests::SpaceOf( m, you ), clear, rays, 1.0f, true );
        const DistanceSettings law;
        auto thump = [ & ]( float x )
        {
            const Vec3 feet{ x, 300, 162 };
            const soundmap::WallSound w = walls::Hear( rays, walltests::SpaceOf( m, feet ), you, feet, clear, 75, solid );
            if ( !w.contact ) return -99.0;
            const Vec3 to = w.contactFrom - you;
            return fartests::Db( DistanceGain( UnitsToMetres( std::sqrt( Dot( to, to ) ) ) + w.contactAside, 75, law ) ) - double( w.contactLoss[ 0 ] );
        };
        const double over = thump( 370 ), beside = thump( 430 ), five = thump( 620 );
        // By hand: 16 units of concrete weigh 935 kg/m2: 11 + 10.5 x log2( 935 / 460 ) = 21.7 dB. Past the wall 9
        // more and half a dB a metre, from where you see the ceiling (up to the wall); and over 6 m in all the
        // distance (5.6 m along and 2 down: 2.9 dB).
        Check( std::fabs( over + 21.7 ) < 0.3 && std::fabs( beside - over + 9.4 ) < 1.0 && std::fabs( five - over + 14.7 ) < 1.0,
            Fmt( "right over you its bass comes out at %.1f dB (-21.7 by hand), just past your wall %.1f, 5.6 m past it %.1f", over, beside, five ) );
        double worst = 0.0, sinks = 0.0, last = thump( 1190 );
        int heard = 0, gone = 0;
        for ( float x = 1190; x >= 370; x -= 20 )
        {
            const double now = thump( x );
            if ( now > -60.0 && last > -60.0 ) worst = std::max( worst, std::fabs( now - last ) );
            if ( now > -60.0 && last <= -60.0 ) worst = std::max( worst, now + 60.0 );
            sinks = std::max( sinks, last - now );
            ( now > -60.0 ? heard : gone )++;
            last = now;
        }
        Check( worst < 10.0 && sinks < 0.5 && heard > 20 && gone > 5, Fmt( "coming closer upstairs: steps of 20 units change by %.1f dB at most, never quieter (%.1f), nothing from more than 12 m (%d heard, %d not)", worst, sinks, heard, gone ) );
        const double yard = thump( 1400 ), other = std::max( { thump( 1620 ), thump( 1800 ), thump( 2000 ) } );
        Check( yard < -90.0 && other < -90.0, "nothing from a step in the air beside the house, nor from the house 10 m on with its floor as high" );
        // A light wooden floor drums.
        float slab[ 3 ], board[ 3 ];
        walls::ContactLossDb( 460.0f, slab );
        walls::ContactLossDb( 60.0f, board );
        Check( slab[ 0 ] == 11.0f && slab[ 1 ] == 23.0f && slab[ 2 ] == 37.0f && board[ 0 ] == 6.0f, Fmt( "20 cm of concrete takes %.0f / %.0f / %.0f dB from a step, 10 cm of wood %.0f / %.0f / %.0f", slab[ 0 ], slab[ 1 ], slab[ 2 ], board[ 0 ], board[ 1 ], board[ 2 ] ) );
    }

    // All together in the engine: two rooms, 3 cm of wood between them, its door shut.
    void TestNextDoorInEngine()
    {
        std::puts( "next door in the engine: a wooden wall, the door shut" );
        Scene s( 0.1f );
        for ( const AcousticMaterial& m : AddonMaterials() ) if ( m.name == "wood" ) { AcousticMaterial wood = m; std::fill( wood.absorption, wood.absorption + 3, 0.1f ); s.materials.push_back( wood ); }
        s.world->surfaces.push_back( "wood" );
        s.world->surfaceMaterial.push_back( 2 );
        const float thick = 0.03f / kMetresPerUnit;
        s.Shell( { 0, 0, 0 }, { 816, 400, 144 } );
        s.Add( { 400, 0, 0 }, { 400 + thick, 180, 144 }, 2 );
        s.Add( { 400, 228, 0 }, { 400 + thick, 400, 144 }, 2 );
        s.Add( { 400, 180, 96 }, { 400 + thick, 228, 144 }, 2 );
        auto m = std::make_shared<SoundMap>();
        EngineRig rig;
        if ( !s.Bake( *m, { { 200, 200, 64 } }, { Door{ 42, "prop_door_rotating", { 398, 178, 0 }, { 404, 230, 96 } } } ) || m->doors.empty() || !rig.Start() ) { Check( false, "the two rooms bake with their door, the engine starts" ); return; }
        rig.Use( s, m );
        rig.engine.SetDoorOpen( 0, 0.0f );
        double loss[ 2 ];
        for ( int k = 0; k < 2; k++ )
        {
            double at[ 2 ];
            for ( int blocks = 0; blocks < 2; blocks++ )
            {
                OcclusionSettings o;
                o.walls = true;
                o.blocks = blocks == 1;
                for ( float& f : o.floor ) f = 0.0f;
                rig.engine.GetOcclusion()->SetSettings( o );
                at[ blocks ] = BandDb( rig.Hear( { 250, 330, 64 }, { 600, 330, 64 }, k ? 140 : 75 ), 2500.0f ).Both();
                rig.Render( 3.0f );
            }
            loss[ k ] = at[ 0 ] - at[ 1 ];
        }
        Check( loss[ 0 ] >= 12.0 && std::fabs( loss[ 1 ] ) < 1.0, Fmt( "a voice next door is %.1f dB quieter than before, a gun %.1f", loss[ 0 ], loss[ 1 ] ) );
        rig.engine.Shutdown();
    }

    void All()
    {
        TestRealWalls();
        TestStepsUpstairs();
        TestNextDoorInEngine();
    }
}
