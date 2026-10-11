#include "loader.h"

#include <windows.h>
#include <delayimp.h>

#include <cstdlib>
#include <iterator>
#include <string>

namespace pbs
{
    namespace
    {
        HMODULE g_phonon = nullptr;

        std::string Narrow( const std::wstring& w )
        {
            if ( w.empty() ) return {};
            int len = WideCharToMultiByte( CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr );
            std::string s( len, '\0' );
            WideCharToMultiByte( CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), len, nullptr, nullptr );
            return s;
        }
    }

    std::wstring ModuleDirectory()
    {
        HMODULE self = nullptr;
        GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>( &ModuleDirectory ), &self );

        wchar_t path[ MAX_PATH * 2 ] = {};
        DWORD len = GetModuleFileNameW( self, path, (DWORD)std::size( path ) );
        std::wstring dir( path, len );
        size_t slash = dir.find_last_of( L"\\/" );
        return slash == std::wstring::npos ? std::wstring() : dir.substr( 0, slash + 1 );
    }

    bool LoadSteamAudio( std::string& error )
    {
        if ( g_phonon ) return true;

        std::wstring path = ModuleDirectory() + L"phonon.dll";
        if ( GetFileAttributesW( path.c_str() ) == INVALID_FILE_ATTRIBUTES )
        {
            error = "phonon.dll not found next to the module: " + Narrow( path );
            return false;
        }

        // LOAD_WITH_ALTERED_SEARCH_PATH makes phonon.dll's own dependencies resolve from its
        // folder too. The delay-load helper later finds this already-loaded module by name.
        g_phonon = LoadLibraryExW( path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH );
        if ( !g_phonon )
        {
            error = "LoadLibrary failed for " + Narrow( path ) + " (error " + std::to_string( GetLastError() ) + ")";
            return false;
        }
        return true;
    }

    void UnloadSteamAudio()
    {
        if ( !g_phonon ) return;
        // Drops the delay-load helper's reference and resets its thunks, so a later load
        // resolves the functions again instead of jumping into a freed library.
        __FUnloadDelayLoadedDLL2( "phonon.dll" );
        FreeLibrary( g_phonon );
        g_phonon = nullptr;
    }

    bool IsSteamAudioLoaded()
    {
        return g_phonon != nullptr;
    }

    int BumpProcessOpenCount()
    {
        wchar_t buf[ 32 ] = {};
        int count = 0;
        if ( GetEnvironmentVariableW( L"PBS_MODULE_OPEN_COUNT", buf, (DWORD)std::size( buf ) ) > 0 )
            count = _wtoi( buf );
        count++;
        SetEnvironmentVariableW( L"PBS_MODULE_OPEN_COUNT", std::to_wstring( count ).c_str() );
        return count;
    }
}
