#include "cache_file.h"

#include <windows.h>

#include <cstring>

namespace pbs::cache
{
    namespace
    {
        constexpr char kMagic[ 8 ] = { 'P', 'B', 'S', 'C', 'A', 'C', 'H', 'E' };

#pragma pack( push, 1 )
        struct Header
        {
            char magic[ 8 ];
            uint32_t formatVersion;
            uint32_t headerSize;
            char kind[ 16 ];
            uint64_t mapChecksum;
            uint32_t settingsVersion;
            uint32_t steamAudioVersion;
            uint64_t payloadSize;
            uint64_t payloadHash;
        };
#pragma pack( pop )

        std::string LastError( const char* what )
        {
            return std::string( what ) + " (Windows error " + std::to_string( GetLastError() ) + ")";
        }

        bool WriteAll( HANDLE h, const void* data, size_t size )
        {
            const uint8_t* p = static_cast<const uint8_t*>( data );
            while ( size > 0 )
            {
                const DWORD chunk = DWORD( size > ( 1u << 30 ) ? ( 1u << 30 ) : size );
                DWORD written = 0;
                if ( !WriteFile( h, p, chunk, &written, nullptr ) || written == 0 ) return false;
                p += written;
                size -= written;
            }
            return true;
        }
    }

    uint64_t Hash( const uint8_t* data, size_t size, uint64_t seed )
    {
        // FNV-1a, 64-bit.
        uint64_t h = seed;
        for ( size_t i = 0; i < size; i++ )
        {
            h ^= data[ i ];
            h *= 0x100000001b3ull;
        }
        return h;
    }

    bool Write( const std::wstring& path, const Key& key, const std::vector<uint8_t>& payload, std::string& error, Fault fault )
    {
        Header header{};
        std::memcpy( header.magic, kMagic, sizeof( kMagic ) );
        header.formatVersion = kFormatVersion;
        header.headerSize = sizeof( Header );
        strncpy_s( header.kind, key.kind.c_str(), _TRUNCATE );
        header.mapChecksum = key.mapChecksum;
        header.settingsVersion = key.settingsVersion;
        header.steamAudioVersion = key.steamAudioVersion;
        header.payloadSize = payload.size();
        header.payloadHash = Hash( payload.data(), payload.size() );

        const std::wstring temp = path + L".tmp";
        HANDLE h = CreateFileW( temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr );
        if ( h == INVALID_HANDLE_VALUE )
        {
            error = LastError( "can't create the cache file" );
            return false;
        }
        size_t bytes = payload.size();
        if ( fault == Fault::Interrupt || fault == Fault::DiskFull ) bytes /= 2;
        bool ok = WriteAll( h, &header, sizeof( header ) ) && WriteAll( h, payload.data(), bytes );
        if ( fault == Fault::Interrupt )
        {
            // The game went away mid-write: the temp file stays behind, half written.
            CloseHandle( h );
            error = "interrupted (test)";
            return false;
        }
        if ( fault == Fault::DiskFull ) ok = false;
        ok = ok && FlushFileBuffers( h );
        CloseHandle( h );
        if ( !ok )
        {
            error = fault == Fault::DiskFull ? "disk full (test)" : LastError( "writing the cache failed" );
            DeleteFileW( temp.c_str() );
            return false;
        }
        if ( !MoveFileExW( temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH ) )
        {
            error = LastError( "replacing the cache file failed" );
            DeleteFileW( temp.c_str() );
            return false;
        }
        return true;
    }

    bool Read( const std::wstring& path, const Key& key, std::vector<uint8_t>& payload, std::string& error )
    {
        payload.clear();
        HANDLE h = CreateFileW( path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr );
        if ( h == INVALID_HANDLE_VALUE )
        {
            error = "missing";
            return false;
        }
        LARGE_INTEGER size{};
        GetFileSizeEx( h, &size );
        Header header{};
        DWORD read = 0;
        bool ok = size.QuadPart >= LONGLONG( sizeof( Header ) ) && ReadFile( h, &header, sizeof( header ), &read, nullptr ) && read == sizeof( header );
        if ( !ok || std::memcmp( header.magic, kMagic, sizeof( kMagic ) ) != 0 ) error = "not a PBS cache file";
        else if ( header.formatVersion != kFormatVersion || header.headerSize != sizeof( Header ) ) error = "old cache format";
        else if ( key.kind != std::string( header.kind, strnlen( header.kind, sizeof( header.kind ) ) ) ) error = "different kind of data";
        else if ( header.mapChecksum != key.mapChecksum ) error = "made for a different version of this map";
        else if ( header.settingsVersion != key.settingsVersion ) error = "made with different settings or materials";
        else if ( header.steamAudioVersion != key.steamAudioVersion ) error = "made with a different Steam Audio version";
        else if ( uint64_t( size.QuadPart ) != sizeof( Header ) + header.payloadSize ) error = "truncated or padded (corrupt)";
        else
        {
            payload.resize( size_t( header.payloadSize ) );
            size_t done = 0;
            while ( done < payload.size() )
            {
                const DWORD chunk = DWORD( payload.size() - done > ( 1u << 30 ) ? ( 1u << 30 ) : payload.size() - done );
                if ( !ReadFile( h, payload.data() + done, chunk, &read, nullptr ) || read == 0 ) break;
                done += read;
            }
            if ( done != payload.size() ) error = "read failed";
            else if ( Hash( payload.data(), payload.size() ) != header.payloadHash ) error = "corrupt (checksum mismatch)";
            else
            {
                CloseHandle( h );
                return true;
            }
        }
        CloseHandle( h );
        payload.clear();
        return false;
    }
}
