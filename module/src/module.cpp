// PBS client module, milestone M1: load and unload cleanly in the 64-bit client, across
// map changes, with a Steam Audio context that can be created and released repeatedly.
// Everything here runs on GMod's main thread; there are no worker threads yet.

#include "GarrysMod/Lua/Interface.h"
#include "loader.h"
#include "version.h"

#include <windows.h>
#include <psapi.h>
#include <phonon.h>

#include <mutex>
#include <string>

#pragma comment( lib, "psapi.lib" )

using namespace GarrysMod::Lua;

namespace
{
    // Module state. GMod may unload and reload the module on every map (hypothesis H-23),
    // so all of it is reset in GMOD_MODULE_OPEN rather than relying on static initialisation.
    IPLContext g_context = nullptr;
    int g_moduleOpens = 0;      // opens seen by this copy of the DLL in memory
    int g_processOpens = 0;     // opens seen by the process, across DLL reloads

    std::mutex g_logMutex;
    std::string g_lastLog;

    void IPLCALL OnSteamAudioLog( IPLLogLevel level, const char* message )
    {
        std::lock_guard<std::mutex> lock( g_logMutex );
        g_lastLog = std::to_string( (int)level ) + ": " + ( message ? message : "" );
    }

    bool CreateContext( IPLContext* out, std::string& error )
    {
        IPLContextSettings settings{};
        settings.version = STEAMAUDIO_VERSION;
        settings.logCallback = OnSteamAudioLog;
        IPLerror result = iplContextCreate( &settings, out );
        if ( result != IPL_STATUS_SUCCESS )
        {
            error = "iplContextCreate failed with status " + std::to_string( (int)result );
            *out = nullptr;
            return false;
        }
        return true;
    }

    void ReleaseContext()
    {
        if ( g_context ) iplContextRelease( &g_context );
        g_context = nullptr;
    }

    double PrivateMegabytes()
    {
        PROCESS_MEMORY_COUNTERS_EX counters{};
        counters.cb = sizeof( counters );
        if ( !GetProcessMemoryInfo( GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>( &counters ), sizeof( counters ) ) )
            return -1.0;
        return counters.PrivateUsage / ( 1024.0 * 1024.0 );
    }
}

// pbs.Version() -> string
LUA_FUNCTION( Version )
{
    LUA->PushString( PBS_VERSION );
    return 1;
}

// pbs.Init() -> ok, error
// Loads phonon.dll from garrysmod/lua/bin and creates the Steam Audio context.
LUA_FUNCTION( Init )
{
    std::string error;
    if ( !pbs::LoadSteamAudio( error ) )
    {
        LUA->PushBool( false );
        LUA->PushString( error.c_str() );
        return 2;
    }
    if ( !g_context && !CreateContext( &g_context, error ) )
    {
        LUA->PushBool( false );
        LUA->PushString( error.c_str() );
        return 2;
    }
    LUA->PushBool( true );
    return 1;
}

// pbs.Shutdown(): releases everything in reverse order of creation.
LUA_FUNCTION( Shutdown )
{
    (void)LUA;
    ReleaseContext();
    pbs::UnloadSteamAudio();
    return 0;
}

// pbs.ContextCycle( n ) -> failures, error
// Creates and releases n extra contexts; used by the M1 leak test.
LUA_FUNCTION( ContextCycle )
{
    int n = (int)LUA->CheckNumber( 1 );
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
        IPLContext context = nullptr;
        if ( !CreateContext( &context, error ) ) { failures++; continue; }
        iplContextRelease( &context );
    }
    LUA->PushNumber( failures );
    if ( failures > 0 ) { LUA->PushString( error.c_str() ); return 2; }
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
    LUA->PushBool( g_context != nullptr );              LUA->SetField( -2, "context" );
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
    g_context = nullptr;
    g_moduleOpens++;
    g_processOpens = pbs::BumpProcessOpenCount();
    {
        std::lock_guard<std::mutex> lock( g_logMutex );
        g_lastLog.clear();
    }

    LUA->PushSpecial( SPECIAL_GLOB );
    LUA->CreateTable();
    LUA->PushCFunction( Version );      LUA->SetField( -2, "Version" );
    LUA->PushCFunction( Init );         LUA->SetField( -2, "Init" );
    LUA->PushCFunction( Shutdown );     LUA->SetField( -2, "Shutdown" );
    LUA->PushCFunction( ContextCycle ); LUA->SetField( -2, "ContextCycle" );
    LUA->PushCFunction( Info );         LUA->SetField( -2, "Info" );
    LUA->SetField( -2, "pbs" );
    LUA->Pop();
    return 0;
}

GMOD_MODULE_CLOSE()
{
    (void)LUA;
    ReleaseContext();
    pbs::UnloadSteamAudio();
    return 0;
}
