#include "diagnostics.h"

#include "loader.h"

#include <windows.h>
#include <psapi.h>
#include <tlhelp32.h>

#include <chrono>
#include <cstdio>
#include <iterator>
#include <vector>

namespace pbs::diag
{
    namespace
    {
        constexpr wchar_t kLogVariable[] = L"PBS_HEAPCHECK_LOG";

        struct Range
        {
            uintptr_t lo = 0, hi = 0;
            bool Has( uintptr_t a ) const { return a >= lo && a < hi; }
        };

        Range ModuleRange( HMODULE m )
        {
            MODULEINFO info{};
            if ( !m || !GetModuleInformation( GetCurrentProcess(), m, &info, sizeof( info ) ) ) return {};
            const uintptr_t base = reinterpret_cast<uintptr_t>( info.lpBaseOfDll );
            return { base, base + info.SizeOfImage };
        }

        bool SafeRelative( const std::string& s )
        {
            if ( s.empty() || s.size() > 128 || s[ 0 ] == '/' || s[ 0 ] == '\\' || s.find( ".." ) != std::string::npos ) return false;
            for ( char c : s )
                if ( !( ( c >= 'a' && c <= 'z' ) || ( c >= 'A' && c <= 'Z' ) || ( c >= '0' && c <= '9' ) || c == '_' || c == '-' || c == '.' || c == '/' ) ) return false;
            return true;
        }
    }

    HeapReport CheckHeaps()
    {
        const auto t0 = std::chrono::steady_clock::now();
        HeapReport r;
        std::vector<HANDLE> heaps( 512 );
        DWORD n = GetProcessHeaps( DWORD( heaps.size() ), heaps.data() );
        if ( n > heaps.size() )
        {
            heaps.resize( n + 16 );
            n = GetProcessHeaps( DWORD( heaps.size() ), heaps.data() );
        }
        r.heaps = int( n < heaps.size() ? n : heaps.size() );
        for ( int i = 0; i < r.heaps; i++ )
            if ( !HeapValidate( heaps[ size_t( i ) ], 0, nullptr ) ) r.bad++;
        r.ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - t0 ).count();
        return r;
    }

    ThreadReport CountThreads()
    {
        ThreadReport r;
        HMODULE self = nullptr;
        GetModuleHandleExW( GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>( &CountThreads ), &self );
        const Range mine = ModuleRange( self ), phonon = ModuleRange( GetModuleHandleW( L"phonon.dll" ) );

        using QueryThread = LONG( NTAPI* )( HANDLE, int, PVOID, ULONG, PULONG );
        const auto query = reinterpret_cast<QueryThread>( GetProcAddress( GetModuleHandleW( L"ntdll.dll" ), "NtQueryInformationThread" ) );
        const HANDLE snap = CreateToolhelp32Snapshot( TH32CS_SNAPTHREAD, 0 );
        if ( snap == INVALID_HANDLE_VALUE ) return r;
        THREADENTRY32 e{};
        e.dwSize = sizeof( e );
        const DWORD pid = GetCurrentProcessId();
        for ( BOOL ok = Thread32First( snap, &e ); ok; ok = Thread32Next( snap, &e ) )
        {
            if ( e.th32OwnerProcessID != pid ) continue;
            r.total++;
            if ( !query ) continue;
            const HANDLE h = OpenThread( THREAD_QUERY_INFORMATION, FALSE, e.th32ThreadID );
            if ( !h ) continue;
            uintptr_t start = 0;
            if ( query( h, 9 /* ThreadQuerySetWin32StartAddress */, &start, sizeof( start ), nullptr ) == 0 )
            {
                if ( mine.Has( start ) ) r.module++;
                if ( phonon.Has( start ) ) r.phonon++;
            }
            CloseHandle( h );
        }
        CloseHandle( snap );
        return r;
    }

    void SetLog( const std::string& relative )
    {
        if ( relative.empty() ) { SetEnvironmentVariableW( kLogVariable, nullptr ); return; }
        if ( !SafeRelative( relative ) ) return;
        SetEnvironmentVariableW( kLogVariable, std::wstring( relative.begin(), relative.end() ).c_str() );
    }

    std::string Log()
    {
        wchar_t buf[ 256 ] = {};
        const DWORD n = GetEnvironmentVariableW( kLogVariable, buf, DWORD( std::size( buf ) ) );
        if ( n == 0 || n >= std::size( buf ) ) return {};
        std::string s;
        for ( DWORD i = 0; i < n; i++ ) s += char( buf[ i ] );
        return SafeRelative( s ) ? s : std::string();
    }

    void Append( const std::string& line )
    {
        const std::string relative = Log();
        if ( relative.empty() ) return;
        std::wstring path = ModuleDirectory() + L"..\\..\\data\\";
        for ( char c : relative ) path += wchar_t( c == '/' ? '\\' : c );
        FILE* f = _wfopen( path.c_str(), L"ab" );
        if ( !f ) return;
        std::fwrite( line.data(), 1, line.size(), f );
        std::fputc( '\n', f );
        std::fclose( f );
    }

    std::string ToJson( const HeapReport& h )
    {
        char buf[ 128 ];
        std::snprintf( buf, sizeof( buf ), "{\"heaps\":%d,\"bad\":%d,\"ms\":%.1f}", h.heaps, h.bad, h.ms );
        return buf;
    }

    std::string ToJson( const ThreadReport& t )
    {
        char buf[ 128 ];
        std::snprintf( buf, sizeof( buf ), "{\"total\":%d,\"module\":%d,\"phonon\":%d}", t.total, t.module, t.phonon );
        return buf;
    }
}
