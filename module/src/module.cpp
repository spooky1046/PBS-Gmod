// PBS client module: Lua bindings for the audio engine.
//
// Every function here runs on GMod's main thread. GMod unloads and reloads the module on
// every map change (verified in M1), so all state is created in Init and destroyed in
// Shutdown / GMOD_MODULE_CLOSE, in the order the plan requires (A16): engine first (which
// stops the audio thread and releases Steam Audio objects), then phonon.dll.

#include "GarrysMod/Lua/Interface.h"
#include "diagnostics.h"
#include "engine/engine.h"
#include "engine/loopback.h"
#include "loader.h"
#include "map_bindings.h"
#include "version.h"

#include <windows.h>
#include <psapi.h>
#include <phonon.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#pragma comment( lib, "psapi.lib" )

using namespace GarrysMod::Lua;

namespace
{
    std::unique_ptr<pbs::Engine> g_engine;
    std::unique_ptr<pbs::LoopbackMeter> g_loopback;
    pbs::EngineSettings g_settings;
    int g_moduleOpens = 0;      // opens seen by this copy of the DLL in memory
    int g_processOpens = 0;     // opens seen by the process, across DLL reloads

    std::mutex g_logMutex;
    std::string g_lastLog;

    void IPLCALL OnSteamAudioLog( IPLLogLevel level, const char* message )
    {
        std::lock_guard<std::mutex> lock( g_logMutex );
        g_lastLog = std::to_string( (int)level ) + ": " + ( message ? message : "" );
    }

    double PrivateMegabytes()
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof( counters );
        if ( !GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &counters ), sizeof( counters ) ) )
            return -1.0;
        return counters.PrivateUsage / ( 1024.0 * 1024.0 );
    }

    void ShutdownEngine()
    {
        pbs::ShutdownMaps();
        pbs::SetMapEngine( nullptr );
        if ( g_loopback ) g_loopback->Stop();
        g_loopback.reset();
        if ( g_engine ) g_engine->Shutdown();
        g_engine.reset();
    }

    pbs::Vec3 CheckVec( ILuaBase* LUA, int first )
    {
        return { float( LUA->CheckNumber( first ) ), float( LUA->CheckNumber( first + 1 ) ), float( LUA->CheckNumber( first + 2 ) ) };
    }

    float OptNumber( ILuaBase* LUA, int index, float fallback )
    {
        return LUA->IsType( index, Type::Number ) ? float( LUA->GetNumber( index ) ) : fallback;
    }

    float FieldNumber( ILuaBase* LUA, int table, const char* key, float fallback )
    {
        LUA->GetField( table, key );
        const float v = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : fallback;
        LUA->Pop();
        return v;
    }

    bool FieldBool( ILuaBase* LUA, int table, const char* key, bool fallback )
    {
        LUA->GetField( table, key );
        const bool v = LUA->IsType( -1, Type::Bool ) ? LUA->GetBool( -1 ) : fallback;
        LUA->Pop();
        return v;
    }
}

// pbs.Version() -> string
LUA_FUNCTION( Version )
{
    LUA->PushString( PBS_VERSION );
    return 1;
}

// pbs.Init( [ { frameSize, maxVoices, limiterCeilingDb } ] ) -> ok, error
// Loads phonon.dll from garrysmod/lua/bin, creates the engine and opens the output device.
LUA_FUNCTION( Init )
{
    std::string error;
    if ( g_engine && g_engine->IsInitialised() )
    {
        LUA->PushBool( true );
        return 1;
    }
    if ( !pbs::LoadSteamAudio( error ) )
    {
        LUA->PushBool( false );
        LUA->PushString( error.c_str() );
        return 2;
    }

    pbs::EngineConfig config;
    if ( LUA->IsType( 1, Type::Table ) )
    {
        config.frameSize = int( FieldNumber( LUA, 1, "frameSize", float( config.frameSize ) ) );
        config.maxVoices = int( FieldNumber( LUA, 1, "maxVoices", float( config.maxVoices ) ) );
        config.limiterCeilingDb = FieldNumber( LUA, 1, "limiterCeilingDb", config.limiterCeilingDb );
    }

    g_engine = std::make_unique<pbs::Engine>();
    if ( !g_engine->Init( config, error ) )
    {
        g_engine.reset();
        LUA->PushBool( false );
        LUA->PushString( error.c_str() );
        return 2;
    }
    pbs::SetMapEngine( g_engine.get() );
    g_engine->SetSettings( g_settings );
    LUA->PushBool( true );
    return 1;
}

// pbs.Shutdown()
LUA_FUNCTION( Shutdown )
{
    (void)LUA;
    ShutdownEngine();
    pbs::UnloadSteamAudio();
    return 0;
}

// pbs.LoadSound( name, bytes ) -> id
// Queues the file for decoding on the engine's worker thread.
LUA_FUNCTION( LoadSound )
{
    const char* name = LUA->CheckString( 1 );
    unsigned int len = 0;
    const char* bytes = LUA->GetString( 2, &len );
    if ( !g_engine || !bytes || len == 0 )
    {
        LUA->PushNumber( 0 );
        return 1;
    }
    std::vector<uint8_t> data( reinterpret_cast<const uint8_t*>( bytes ), reinterpret_cast<const uint8_t*>( bytes ) + len );
    LUA->PushNumber( g_engine->Sounds().Request( name, std::move( data ) ) );
    return 1;
}

// pbs.LoadSoundNow( name, bytes ) -> id (0 = failed), state: decodes on the calling thread.
// For small files only (the Lua side keeps a per-frame budget).
LUA_FUNCTION( LoadSoundNow )
{
    const char* name = LUA->CheckString( 1 );
    unsigned int len = 0;
    const char* bytes = LUA->GetString( 2, &len );
    if ( !g_engine || !bytes || len == 0 )
    {
        LUA->PushNumber( 0 );
        LUA->PushNumber( -2 );
        return 2;
    }
    const std::vector<uint8_t> data( reinterpret_cast<const uint8_t*>( bytes ), reinterpret_cast<const uint8_t*>( bytes ) + len );
    const pbs::SoundId id = g_engine->Sounds().DecodeNow( name, data );
    LUA->PushNumber( id );
    LUA->PushNumber( int( g_engine->Sounds().State( id ) ) );
    return 2;
}

// pbs.SoundState( id ) -> state (1 ready, 0 pending, -1 failed, -2 unknown), error
LUA_FUNCTION( SoundState )
{
    if ( !g_engine )
    {
        LUA->PushNumber( -2 );
        return 1;
    }
    const auto id = pbs::SoundId( LUA->CheckNumber( 1 ) );
    const auto state = g_engine->Sounds().State( id );
    LUA->PushNumber( int( state ) );
    if ( state == pbs::SoundState::Failed )
    {
        LUA->PushString( g_engine->Sounds().Error( id ).c_str() );
        return 2;
    }
    return 1;
}

// pbs.SoundInfo( id ) -> { frames, channels, seconds, loops, loopStart, loopEnd } or nil
LUA_FUNCTION( SoundInfo )
{
    const pbs::SoundData* d = g_engine ? g_engine->Sounds().Get( pbs::SoundId( LUA->CheckNumber( 1 ) ) ) : nullptr;
    if ( !d ) { LUA->PushNil(); return 1; }
    LUA->CreateTable();
    LUA->PushNumber( double( d->frames ) );                         LUA->SetField( -2, "frames" );
    LUA->PushNumber( d->channels );                                 LUA->SetField( -2, "channels" );
    LUA->PushNumber( double( d->frames ) / g_engine->SampleRate() ); LUA->SetField( -2, "seconds" );
    LUA->PushBool( d->Loops() );                                    LUA->SetField( -2, "loops" );
    LUA->PushNumber( double( d->loopStart ) );                      LUA->SetField( -2, "loopStart" );
    LUA->PushNumber( double( d->loopEnd ) );                        LUA->SetField( -2, "loopEnd" );
    LUA->PushNumber( d->bakedReverb );                              LUA->SetField( -2, "bakedReverb" );
    return 1;
}

// pbs.Play( id, x, y, z, vx, vy, vz, volume, pitch, level, flags, loop, speedOfSoundDelay, lowShelfDb, highShelfDb, reverbSend, cabinExempt, attached, ox, oy, oz, inWater, groundDipDb, tailGateDb, group, startSeconds, once, roomSend, directHighDb )
//   -> handle (0 = not played), "ok" | "notready" | "notloaded" | "busy" | "queuefull"
LUA_FUNCTION( Play )
{
    if ( !g_engine )
    {
        LUA->PushNumber( 0 );
        LUA->PushString( "notready" );
        return 2;
    }
    pbs::PlayParams p;
    p.sound = pbs::SoundId( LUA->CheckNumber( 1 ) );
    p.position = CheckVec( LUA, 2 );
    p.velocity = CheckVec( LUA, 5 );
    p.volume = OptNumber( LUA, 8, 1.0f );
    p.pitch = OptNumber( LUA, 9, 1.0f );
    p.level = int( OptNumber( LUA, 10, 75.0f ) );
    p.flags = uint32_t( OptNumber( LUA, 11, 0.0f ) );
    p.loop = LUA->IsType( 12, Type::Bool ) && LUA->GetBool( 12 );
    p.speedOfSoundDelay = LUA->IsType( 13, Type::Bool ) && LUA->GetBool( 13 );
    p.lowShelfDb = std::clamp( OptNumber( LUA, 14, 0.0f ), -24.0f, 12.0f );
    p.highShelfDb = std::clamp( OptNumber( LUA, 15, 0.0f ), -24.0f, 12.0f );
    p.reverbSend = std::clamp( OptNumber( LUA, 16, 1.0f ), 0.0f, 4.0f );
    p.cabinExempt = LUA->IsType( 17, Type::Bool ) && LUA->GetBool( 17 );
    p.attached = LUA->IsType( 18, Type::Bool ) && LUA->GetBool( 18 );
    if ( p.attached ) p.attachOffset = { OptNumber( LUA, 19, 0.0f ), OptNumber( LUA, 20, 0.0f ), OptNumber( LUA, 21, 0.0f ) };
    p.inWater = LUA->IsType( 22, Type::Bool ) && LUA->GetBool( 22 );
    p.groundDipDb = std::clamp( OptNumber( LUA, 23, 0.0f ), -15.0f, 0.0f );
    p.tailGateDb = std::clamp( OptNumber( LUA, 24, 0.0f ), 0.0f, 30.0f );
    p.group = int( std::clamp( OptNumber( LUA, 25, 0.0f ), 0.0f, 65535.0f ) );
    p.startSeconds = std::max( 0.0f, OptNumber( LUA, 26, 0.0f ) );
    p.once = LUA->IsType( 27, Type::Bool ) && LUA->GetBool( 27 );
    p.roomSend = std::clamp( OptNumber( LUA, 28, 1.0f ), 0.0f, 4.0f );
    p.directHighDb = std::clamp( OptNumber( LUA, 29, 0.0f ), -24.0f, 12.0f );
    pbs::PlayResult result;
    LUA->PushNumber( g_engine->Play( p, &result ) );
    static const char* const kResults[] = { "ok", "notready", "notloaded", "busy", "queuefull" };
    LUA->PushString( kResults[ int( result ) ] );
    return 2;
}

// pbs.Update( handle, x, y, z, vx, vy, vz, volume, pitch )
LUA_FUNCTION( Update )
{
    if ( !g_engine ) return 0;
    const auto handle = pbs::VoiceHandle( LUA->CheckNumber( 1 ) );
    g_engine->Update( handle, CheckVec( LUA, 2 ), CheckVec( LUA, 5 ), OptNumber( LUA, 8, 1.0f ), OptNumber( LUA, 9, 1.0f ), LUA->IsType( 10, Type::Bool ) && LUA->GetBool( 10 ) );
    return 0;
}

// pbs.VoiceDirection( handle ) -> x, y, z (listener space: right, up, back), lx, ly, lz | nil
LUA_FUNCTION( VoiceDirection )
{
    pbs::Vec3 d, l;
    if ( !g_engine || !g_engine->VoiceDirection( pbs::VoiceHandle( LUA->CheckNumber( 1 ) ), d, l ) ) { LUA->PushNil(); return 1; }
    LUA->PushNumber( d.x ); LUA->PushNumber( d.y ); LUA->PushNumber( d.z );
    LUA->PushNumber( l.x ); LUA->PushNumber( l.y ); LUA->PushNumber( l.z );
    return 6;
}

// pbs.VoiceEnergy( handle ) -> directLeft, directRight, pathLeft, pathRight (sums of squares
// so far), occlusion (1 = clear), baked pathing in use | nil. Tests.
LUA_FUNCTION( VoiceEnergy )
{
    double e[ 4 ] = {};
    float occlusion = 1.0f;
    bool pathing = false;
    if ( !g_engine || !g_engine->VoiceEnergy( pbs::VoiceHandle( LUA->CheckNumber( 1 ) ), e, occlusion, pathing ) ) { LUA->PushNil(); return 1; }
    for ( double x : e ) LUA->PushNumber( x );
    LUA->PushNumber( occlusion );
    LUA->PushBool( pathing );
    return 6;
}

// pbs.VoiceAlive( handle ) -> bool: still playing. Tests.
LUA_FUNCTION( VoiceAlive )
{
    LUA->PushBool( g_engine && g_engine->VoiceAlive( pbs::VoiceHandle( LUA->CheckNumber( 1 ) ) ) );
    return 1;
}

// pbs.Meter() -> dryLeft, dryRight, wetLeft, wetRight (sums of squares so far), frames. Tests.
LUA_FUNCTION( Meter )
{
    double m[ 5 ] = {};
    if ( g_engine ) g_engine->Meter( m );
    for ( double x : m ) LUA->PushNumber( x );
    return 5;
}

// pbs.EarRing( intensity 0..1, [tone 0..1] )
LUA_FUNCTION( EarRing )
{
    if ( g_engine ) g_engine->EarRing( std::clamp( OptNumber( LUA, 1, 0.5f ), 0.0f, 1.0f ), std::clamp( OptNumber( LUA, 2, 1.0f ), 0.0f, 1.0f ) );
    return 0;
}

// pbs.Deafen( silence, recovery, [tone 0..1], [depth 0..1] ): deafness after a blast (PBS 2):
// `silence` seconds of near-total silence under the ringing tone, then hearing comes back over
// `recovery` seconds, the bass first.
LUA_FUNCTION( Deafen )
{
    if ( !g_engine ) return 0;
    pbs::DeafParams p;
    p.silence = float( LUA->CheckNumber( 1 ) );
    p.recovery = float( LUA->CheckNumber( 2 ) );
    p.tone = std::clamp( OptNumber( LUA, 3, 1.0f ), 0.0f, 1.0f );
    p.depth = std::clamp( OptNumber( LUA, 4, 1.0f ), 0.0f, 1.0f );
    g_engine->Deafen( p );
    return 0;
}

// pbs.Undeafen( [fade seconds] ): ends a deafness early (you respawned).
LUA_FUNCTION( Undeafen )
{
    if ( g_engine ) g_engine->EndDeafness( OptNumber( LUA, 1, 0.5f ) );
    return 0;
}

// pbs.Hearing() -> 0..1: how much you hear right now (1 when not deaf); voice chat follows it.
LUA_FUNCTION( Hearing )
{
    LUA->PushNumber( g_engine ? g_engine->Hearing() : 1.0 );
    return 1;
}

// pbs.SetBodies( { x1, y1, z1, x2, y2, z2, radius, ... } ): people and NPCs near you, as capsules
LUA_FUNCTION( SetBodies )
{
    if ( !g_engine ) return 0;
    std::vector<pbs::Body> bodies;
    if ( LUA->IsType( 1, Type::Table ) )
    {
        const int n = int( LUA->ObjLen( 1 ) );
        for ( int i = 1; i + 6 <= n && bodies.size() < 24; i += 7 )
        {
            float v[ 7 ];
            for ( int k = 0; k < 7; k++ )
            {
                LUA->PushNumber( double( i + k ) );
                LUA->GetTable( 1 );
                v[ k ] = LUA->IsType( -1, Type::Number ) ? float( LUA->GetNumber( -1 ) ) : 0.0f;
                LUA->Pop();
            }
            bodies.push_back( { { v[ 0 ], v[ 1 ], v[ 2 ] }, { v[ 3 ], v[ 4 ], v[ 5 ] }, v[ 6 ] } );
        }
    }
    g_engine->SetBodies( bodies );
    return 0;
}

// pbs.MadeSound( "crack" ) -> sound id of a sound PBS makes itself (0 when unknown)
LUA_FUNCTION( MadeSound )
{
    if ( !g_engine ) { LUA->PushNumber( 0 ); return 1; }
    const std::string kind = LUA->CheckString( 1 );
    pbs::SoundId id = 0;
    if ( kind == "crack" ) id = g_engine->Sounds().AddMade( "pbs:crack", pbs::MakeBulletCrack( g_engine->SampleRate(), 7u ) );
    else if ( kind == "thump" ) id = g_engine->Sounds().AddMade( "pbs:thump", pbs::MakeBlastThump( g_engine->SampleRate() ) );
    else if ( kind == "noise" ) id = g_engine->Sounds().AddMade( "pbs:noise", pbs::MakeNoise( g_engine->SampleRate() ) );
    LUA->PushNumber( id );
    return 1;
}

// pbs.SetSubmerged( bool ): the listener is in water the map doesn't have (GWater2)
LUA_FUNCTION( SetSubmerged )
{
    if ( g_engine ) g_engine->SetSubmerged( LUA->IsType( 1, Type::Bool ) && LUA->GetBool( 1 ) );
    return 0;
}

// pbs.Stop( handle, [fadeSeconds] )
LUA_FUNCTION( Stop )
{
    if ( !g_engine ) return 0;
    g_engine->Stop( pbs::VoiceHandle( LUA->CheckNumber( 1 ) ), OptNumber( LUA, 2, 0.0f ) );
    return 0;
}

// pbs.StopAll()
LUA_FUNCTION( StopAll )
{
    (void)LUA;
    if ( g_engine ) g_engine->StopAll();
    return 0;
}

// pbs.SetListener( px, py, pz, fx, fy, fz, ux, uy, uz, vx, vy, vz )
LUA_FUNCTION( SetListener )
{
    if ( !g_engine ) return 0;
    pbs::ListenerState l;
    l.position = CheckVec( LUA, 1 );
    l.forward = CheckVec( LUA, 4 );
    l.up = CheckVec( LUA, 7 );
    l.velocity = CheckVec( LUA, 10 );
    g_engine->SetListener( l );
    return 0;
}

// pbs.SetSettings( { masterGain, dopplerAmount, hrtf, airAbsorption, referenceMetres,
//                    levelCompression, rolloff, distanceScale, maxRangeScale } )
// Missing keys keep their current value. Values are clamped to safe ranges.
LUA_FUNCTION( SetSettings )
{
    LUA->CheckType( 1, Type::Table );
    pbs::EngineSettings& s = g_settings;
    s.masterGain = std::clamp( FieldNumber( LUA, 1, "masterGain", s.masterGain ), 0.0f, 2.0f );
    s.calibrationGain = std::clamp( FieldNumber( LUA, 1, "calibrationGain", s.calibrationGain ), 0.0f, 4.0f );
    s.dopplerAmount = std::clamp( FieldNumber( LUA, 1, "dopplerAmount", s.dopplerAmount ), 0.0f, 2.0f );
    s.hrtf = FieldBool( LUA, 1, "hrtf", s.hrtf );
    s.airAbsorption = FieldBool( LUA, 1, "airAbsorption", s.airAbsorption );
    s.widthBoost = std::clamp( FieldNumber( LUA, 1, "widthBoost", s.widthBoost ), 0.0f, 1.0f );
    s.heightBoost = std::clamp( FieldNumber( LUA, 1, "heightBoost", s.heightBoost ), 0.0f, 1.0f );
    s.cabinMuffle = std::clamp( FieldNumber( LUA, 1, "cabinMuffle", s.cabinMuffle ), 0.0f, 1.0f );
    s.ringToneLevel = std::clamp( FieldNumber( LUA, 1, "ringToneLevel", s.ringToneLevel ), 0.0f, 0.126f );
    s.wind = std::clamp( FieldNumber( LUA, 1, "wind", s.wind ), 0.0f, 1.0f );
    s.bodyBlock = std::clamp( FieldNumber( LUA, 1, "bodyBlock", s.bodyBlock ), 0.0f, 1.0f );
    s.otherRooms = std::clamp( FieldNumber( LUA, 1, "otherRooms", s.otherRooms ), 0.0f, 3.0f );
    s.earlyLevel = std::clamp( FieldNumber( LUA, 1, "earlyLevel", s.earlyLevel ), 0.0f, 4.5f );
    s.wallSound = std::clamp( FieldNumber( LUA, 1, "wallSound", s.wallSound ), 0.0f, 3.0f );
    s.farRoom = std::clamp( FieldNumber( LUA, 1, "farRoom", s.farRoom ), 0.0f, 1.0f );
    s.tone.lowCutHz = std::clamp( FieldNumber( LUA, 1, "toneLowCut", s.tone.lowCutHz ), 0.0f, 20000.0f );
    s.tone.highCutHz = std::clamp( FieldNumber( LUA, 1, "toneHighCut", s.tone.highCutHz ), 0.0f, 20000.0f );
    s.tone.driveDb = std::clamp( FieldNumber( LUA, 1, "toneDrive", s.tone.driveDb ), 0.0f, 40.0f );
    s.distance.referenceMetres = std::clamp( FieldNumber( LUA, 1, "referenceMetres", s.distance.referenceMetres ), 0.1f, 50.0f );
    s.distance.levelCompression = std::clamp( FieldNumber( LUA, 1, "levelCompression", s.distance.levelCompression ), 0.0f, 1.0f );
    s.distance.rolloff = std::clamp( FieldNumber( LUA, 1, "rolloff", s.distance.rolloff ), 0.25f, 2.0f );
    s.distance.distanceScale = std::clamp( FieldNumber( LUA, 1, "distanceScale", s.distance.distanceScale ), 0.1f, 10.0f );
    s.distance.maxRangeScale = std::clamp( FieldNumber( LUA, 1, "maxRangeScale", s.distance.maxRangeScale ), 0.1f, 10.0f );
    s.distance.fadeStart = std::clamp( FieldNumber( LUA, 1, "fadeStart", s.distance.fadeStart ), 0.05f, 1.0f );
    s.distance.fadeEnd = std::clamp( FieldNumber( LUA, 1, "fadeEnd", s.distance.fadeEnd ), 0.1f, 2.0f );
    s.distance.full = std::clamp( FieldNumber( LUA, 1, "fullDistance", s.distance.full ), 0.0f, 2.0f );
    if ( g_engine ) g_engine->SetSettings( s );
    return 0;
}

// pbs.DefaultSettings() -> table of the engine's built-in defaults (the fitted distance model
// and calibration), used when a setting is left on "auto".
LUA_FUNCTION( DefaultSettings )
{
    const pbs::EngineSettings d;
    LUA->CreateTable();
    LUA->PushNumber( d.calibrationGain );           LUA->SetField( -2, "calibrationGain" );
    LUA->PushNumber( d.dopplerAmount );             LUA->SetField( -2, "dopplerAmount" );
    LUA->PushNumber( d.distance.referenceMetres );  LUA->SetField( -2, "referenceMetres" );
    LUA->PushNumber( d.distance.levelCompression ); LUA->SetField( -2, "levelCompression" );
    LUA->PushNumber( d.distance.rolloff );          LUA->SetField( -2, "rolloff" );
    LUA->PushNumber( d.distance.distanceScale );    LUA->SetField( -2, "distanceScale" );
    LUA->PushNumber( d.distance.maxRangeScale );    LUA->SetField( -2, "maxRangeScale" );
    LUA->PushNumber( d.distance.fadeStart );        LUA->SetField( -2, "fadeStart" );
    LUA->PushNumber( d.distance.fadeEnd );          LUA->SetField( -2, "fadeEnd" );
    return 1;
}

// pbs.SetPaused( paused )
LUA_FUNCTION( SetPaused )
{
    if ( g_engine ) g_engine->SetPaused( LUA->GetBool( 1 ) );
    return 0;
}

// pbs.RestartDevice() -> ok, error
LUA_FUNCTION( RestartDevice )
{
    std::string error;
    const bool ok = g_engine && g_engine->RestartDevice( error );
    LUA->PushBool( ok );
    if ( !ok )
    {
        LUA->PushString( g_engine ? error.c_str() : "engine not initialised" );
        return 2;
    }
    return 1;
}

// pbs.Stats() -> table
LUA_FUNCTION( Stats )
{
    LUA->CreateTable();
    if ( !g_engine ) return 1;
    const pbs::EngineStats s = g_engine->Stats();
    LUA->PushNumber( s.activeVoices );          LUA->SetField( -2, "activeVoices" );
    LUA->PushNumber( s.rejectedVoices );        LUA->SetField( -2, "rejectedVoices" );
    LUA->PushNumber( s.stolenVoices );          LUA->SetField( -2, "stolenVoices" );
    LUA->PushNumber( s.droppedCommands );       LUA->SetField( -2, "droppedCommands" );
    LUA->PushNumber( double( s.blocks ) );      LUA->SetField( -2, "blocks" );
    LUA->PushNumber( double( s.lateBlocks ) );  LUA->SetField( -2, "lateBlocks" );
    LUA->PushNumber( s.lastBlockMs );           LUA->SetField( -2, "lastBlockMs" );
    LUA->PushNumber( s.maxBlockMs );            LUA->SetField( -2, "maxBlockMs" );
    LUA->PushNumber( s.limiterReductionDb );    LUA->SetField( -2, "limiterReductionDb" );
    LUA->PushNumber( s.deviceReroutes );        LUA->SetField( -2, "deviceReroutes" );
    LUA->PushNumber( s.deviceStops );           LUA->SetField( -2, "deviceStops" );
    LUA->PushNumber( s.ring );                  LUA->SetField( -2, "ring" );
    LUA->PushBool( s.listenerInWater );         LUA->SetField( -2, "listenerInWater" );
    LUA->PushBool( s.deviceRunning );           LUA->SetField( -2, "deviceRunning" );
    LUA->PushNumber( double( s.soundMemoryBytes ) ); LUA->SetField( -2, "soundMemoryBytes" );
    LUA->PushNumber( s.hearing );               LUA->SetField( -2, "hearing" );
    LUA->PushBool( s.soundMap );                LUA->SetField( -2, "soundMap" );
    LUA->PushNumber( s.listenerRegion + 1 );    LUA->SetField( -2, "listenerRoom" );   // 0: none
    LUA->PushNumber( s.roomReverbs );           LUA->SetField( -2, "roomReverbs" );
    LUA->PushNumber( s.deviceLatencyMs );       LUA->SetField( -2, "deviceLatencyMs" );
    LUA->PushNumber( s.deviceSampleRate );      LUA->SetField( -2, "deviceSampleRate" );
    LUA->PushNumber( g_engine->FrameSize() );   LUA->SetField( -2, "frameSize" );
    LUA->PushNumber( g_engine->SampleRate() );  LUA->SetField( -2, "sampleRate" );
    return 1;
}

// pbs.LoopbackStart() -> ok, error | ok, mode ("process" or "system")
// Records what the output device plays (all applications) to measure real loudness.
LUA_FUNCTION( LoopbackStart )
{
    std::string error;
    if ( !g_loopback ) g_loopback = std::make_unique<pbs::LoopbackMeter>();
    const bool ok = g_loopback->Start( error );
    LUA->PushBool( ok );
    if ( !ok ) { LUA->PushString( error.c_str() ); return 2; }
    LUA->PushString( g_loopback->IsProcessOnly() ? "process" : "system" );
    return 2;
}

// pbs.LoopbackReset()
LUA_FUNCTION( LoopbackReset )
{
    (void)LUA;
    if ( g_loopback ) g_loopback->Reset();
    return 0;
}

// pbs.LoopbackRead() -> rmsDb, peakDb, seconds
LUA_FUNCTION( LoopbackRead )
{
    double rms = -200.0, peak = -200.0, seconds = 0.0, left = -200.0, right = -200.0;
    if ( g_loopback ) { g_loopback->Read( rms, peak, seconds ); g_loopback->ReadChannels( left, right ); }
    LUA->PushNumber( rms );
    LUA->PushNumber( peak );
    LUA->PushNumber( seconds );
    LUA->PushNumber( left );
    LUA->PushNumber( right );
    return 5;
}

// pbs.LoopbackStop()
LUA_FUNCTION( LoopbackStop )
{
    (void)LUA;
    if ( g_loopback ) g_loopback->Stop();
    g_loopback.reset();
    return 0;
}

// pbs.ContextCycle( n ) -> failures, error   (M1 leak test)
LUA_FUNCTION( ContextCycle )
{
    const int n = int( LUA->CheckNumber( 1 ) );
    int failures = 0;
    std::string error;
    if ( !pbs::IsSteamAudioLoaded() && !pbs::LoadSteamAudio( error ) )
    {
        LUA->PushNumber( n );
        LUA->PushString( error.c_str() );
        return 2;
    }
    for ( int i = 0; i < n; i++ )
    {
        IPLContextSettings settings{};
        settings.version = STEAMAUDIO_VERSION;
        settings.logCallback = OnSteamAudioLog;
        IPLContext context = nullptr;
        if ( iplContextCreate( &settings, &context ) != IPL_STATUS_SUCCESS )
        {
            failures++;
            error = "iplContextCreate failed";
            continue;
        }
        iplContextRelease( &context );
    }
    LUA->PushNumber( failures );
    if ( failures > 0 ) { LUA->PushString( error.c_str() ); return 2; }
    return 1;
}

// pbs.HeapCheck( [log] ) -> { heaps, bad, ms, threads, moduleThreads, phononThreads }: are the
// game's heaps intact right now (tests; diagnostics.h). With `log` (a path under
// garrysmod/data), every module close and open from now on also checks and appends a line there.
LUA_FUNCTION( HeapCheck )
{
    if ( LUA->IsType( 1, Type::String ) ) pbs::diag::SetLog( LUA->GetString( 1 ) );
    const pbs::diag::HeapReport h = pbs::diag::CheckHeaps();
    const pbs::diag::ThreadReport t = pbs::diag::CountThreads();
    LUA->CreateTable();
    LUA->PushNumber( h.heaps );    LUA->SetField( -2, "heaps" );
    LUA->PushNumber( h.bad );      LUA->SetField( -2, "bad" );
    LUA->PushNumber( h.ms );       LUA->SetField( -2, "ms" );
    LUA->PushNumber( t.total );    LUA->SetField( -2, "threads" );
    LUA->PushNumber( t.module );   LUA->SetField( -2, "moduleThreads" );
    LUA->PushNumber( t.phonon );   LUA->SetField( -2, "phononThreads" );
    return 1;
}

// pbs.Info() -> table
LUA_FUNCTION( Info )
{
    LUA->CreateTable();
    LUA->PushString( PBS_VERSION );                     LUA->SetField( -2, "version" );
    LUA->PushNumber( STEAMAUDIO_VERSION_MAJOR * 10000 + STEAMAUDIO_VERSION_MINOR * 100 + STEAMAUDIO_VERSION_PATCH );
    LUA->SetField( -2, "steamaudio" );
    LUA->PushBool( pbs::IsSteamAudioLoaded() );         LUA->SetField( -2, "phonon_loaded" );
    LUA->PushBool( g_engine && g_engine->IsInitialised() ); LUA->SetField( -2, "context" );
    LUA->PushNumber( g_moduleOpens );                   LUA->SetField( -2, "module_opens" );
    LUA->PushNumber( g_processOpens );                  LUA->SetField( -2, "process_opens" );
    LUA->PushNumber( PrivateMegabytes() );              LUA->SetField( -2, "private_mb" );
    {
        std::lock_guard<std::mutex> lock( g_logMutex );
        LUA->PushString( g_lastLog.c_str() );           LUA->SetField( -2, "last_log" );
    }
    return 1;
}

GMOD_MODULE_OPEN()
{
    g_engine.reset();
    g_settings = pbs::EngineSettings{};
    g_moduleOpens++;
    g_processOpens = pbs::BumpProcessOpenCount();
    {
        std::lock_guard<std::mutex> lock( g_logMutex );
        g_lastLog.clear();
    }

    struct Entry { const char* name; CFunc fn; };
    const Entry functions[] = {
        { "Version", Version }, { "Init", Init }, { "Shutdown", Shutdown },
        { "LoadSound", LoadSound }, { "LoadSoundNow", LoadSoundNow }, { "SoundState", SoundState }, { "SoundInfo", SoundInfo },
        { "Play", Play }, { "Update", Update }, { "Stop", Stop }, { "StopAll", StopAll }, { "EarRing", EarRing }, { "Deafen", Deafen }, { "Undeafen", Undeafen }, { "Hearing", Hearing }, { "SetBodies", SetBodies }, { "VoiceDirection", VoiceDirection }, { "VoiceEnergy", VoiceEnergy }, { "VoiceAlive", VoiceAlive }, { "Meter", Meter }, { "SetSubmerged", SetSubmerged }, { "MadeSound", MadeSound },
        { "SetListener", SetListener }, { "SetSettings", SetSettings }, { "DefaultSettings", DefaultSettings }, { "SetPaused", SetPaused },
        { "RestartDevice", RestartDevice }, { "Stats", Stats },
        { "LoopbackStart", LoopbackStart }, { "LoopbackReset", LoopbackReset },
        { "LoopbackRead", LoopbackRead }, { "LoopbackStop", LoopbackStop },
        { "ContextCycle", ContextCycle }, { "Info", Info }, { "HeapCheck", HeapCheck },
    };

    LUA->PushSpecial( SPECIAL_GLOB );
    LUA->CreateTable();
    for ( const Entry& e : functions )
    {
        LUA->PushCFunction( e.fn );
        LUA->SetField( -2, e.name );
    }
    pbs::RegisterMapFunctions( LUA );
    LUA->SetField( -2, "pbs" );
    LUA->Pop();

    if ( !pbs::diag::Log().empty() )
    {
        // Tests: the heaps as the next map's PBS finds them (the previous one logged its close).
        const pbs::diag::HeapReport h = pbs::diag::CheckHeaps();
        pbs::diag::Append( "{\"realm\":\"DLL\",\"phase\":\"open\",\"opens\":" + std::to_string( g_processOpens ) + ",\"heap\":" + pbs::diag::ToJson( h ) +
                           ",\"threads\":" + pbs::diag::ToJson( pbs::diag::CountThreads() ) + "}" );
    }
    return 0;
}

GMOD_MODULE_CLOSE()
{
    (void)LUA;
    if ( pbs::diag::Log().empty() )
    {
        ShutdownEngine();
        pbs::UnloadSteamAudio();
        return 0;
    }
    // Tests: was the heap intact before PBS shut down and after, and did every thread of this
    // module end (GMod unloads the DLL right after this)?
    const pbs::diag::HeapReport before = pbs::diag::CheckHeaps();
    const auto t0 = std::chrono::steady_clock::now();
    ShutdownEngine();
    pbs::UnloadSteamAudio();
    const double shutdownMs = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
    const pbs::diag::HeapReport after = pbs::diag::CheckHeaps();
    char ms[ 32 ];
    std::snprintf( ms, sizeof( ms ), "%.1f", shutdownMs );
    pbs::diag::Append( "{\"realm\":\"DLL\",\"phase\":\"close\",\"opens\":" + std::to_string( g_processOpens ) + ",\"before\":" + pbs::diag::ToJson( before ) +
                       ",\"after\":" + pbs::diag::ToJson( after ) + ",\"shutdownMs\":" + ms + ",\"threads\":" + pbs::diag::ToJson( pbs::diag::CountThreads() ) + "}" );
    return 0;
}
