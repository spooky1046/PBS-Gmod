#include "lzma.h"

#include <array>
#include <cstring>

// Written from Igor Pavlov's LZMA specification (lzma-specification.txt in the LZMA SDK, public
// domain). The unpacked size is known up front, so the output itself is the dictionary.

namespace pbs::geo
{
    namespace
    {
        constexpr size_t kHeader = 17;   // id, unpacked size, packed size, properties[5]
        constexpr uint16_t kHalf = 1024; // a probability of one half, of 2048
        constexpr int kStates = 12, kLenStates = 4, kEndPosModel = 14, kFullDistances = 1 << ( kEndPosModel >> 1 );

        uint32_t U32( const uint8_t* p ) { return uint32_t( p[ 0 ] ) | ( uint32_t( p[ 1 ] ) << 8 ) | ( uint32_t( p[ 2 ] ) << 16 ) | ( uint32_t( p[ 3 ] ) << 24 ); }

        struct RangeDecoder
        {
            const uint8_t* at;
            const uint8_t* end;
            uint32_t range = 0xFFFFFFFFu, code = 0;
            bool ok = true;

            // Past the end it reads zeros and says so.
            uint8_t Byte() { if ( at < end ) return *at++; ok = false; return 0; }
            void Init()
            {
                if ( Byte() != 0 ) ok = false;
                for ( int i = 0; i < 4; i++ ) code = ( code << 8 ) | Byte();
                if ( code == range ) ok = false;
            }
            void Normalize() { if ( range < ( 1u << 24 ) ) { range <<= 8; code = ( code << 8 ) | Byte(); } }
            uint32_t Bit( uint16_t& prob )
            {
                const uint32_t bound = ( range >> 11 ) * prob;
                uint32_t bit;
                if ( code < bound ) { prob = uint16_t( prob + ( ( 2048 - prob ) >> 5 ) ); range = bound; bit = 0; }
                else { prob = uint16_t( prob - ( prob >> 5 ) ); code -= bound; range -= bound; bit = 1; }
                Normalize();
                return bit;
            }
            uint32_t Direct( int bits )
            {
                uint32_t v = 0;
                for ( ; bits > 0; bits-- )
                {
                    range >>= 1;
                    code -= range;
                    const uint32_t t = 0u - ( code >> 31 );
                    code += range & t;
                    if ( code == range ) ok = false;
                    Normalize();
                    v = ( v << 1 ) + t + 1;
                }
                return v;
            }
            uint32_t Tree( uint16_t* probs, int bits )
            {
                uint32_t m = 1;
                for ( int i = 0; i < bits; i++ ) m = ( m << 1 ) + Bit( probs[ m ] );
                return m - ( 1u << bits );
            }
            uint32_t ReverseTree( uint16_t* probs, int bits )
            {
                uint32_t m = 1, v = 0;
                for ( int i = 0; i < bits; i++ ) { const uint32_t b = Bit( probs[ m ] ); m = ( m << 1 ) + b; v |= b << i; }
                return v;
            }
        };

        struct LengthDecoder
        {
            uint16_t choice = kHalf, choice2 = kHalf;
            std::array<std::array<uint16_t, 8>, 16> low, mid;
            std::array<uint16_t, 256> high;
            LengthDecoder()
            {
                for ( auto& t : low ) t.fill( kHalf );
                for ( auto& t : mid ) t.fill( kHalf );
                high.fill( kHalf );
            }
            uint32_t Decode( RangeDecoder& rc, uint32_t posState )
            {
                if ( rc.Bit( choice ) == 0 ) return rc.Tree( low[ posState ].data(), 3 );
                if ( rc.Bit( choice2 ) == 0 ) return 8 + rc.Tree( mid[ posState ].data(), 3 );
                return 16 + rc.Tree( high.data(), 8 );
            }
        };

        bool Decode( const uint8_t* in, size_t inSize, int lc, int lp, int pb, std::vector<uint8_t>& out )
        {
            RangeDecoder rc{ in, in + inSize };
            rc.Init();
            std::vector<uint16_t> literal( size_t( 0x300 ) << ( lc + lp ), kHalf );
            std::array<uint16_t, kStates * 16> isMatch, isRep0Long;
            std::array<uint16_t, kStates> isRep, isRepG0, isRepG1, isRepG2;
            std::array<std::array<uint16_t, 64>, kLenStates> posSlot;
            std::array<uint16_t, 1 + kFullDistances - kEndPosModel> posDecoders;
            std::array<uint16_t, 16> align;
            isMatch.fill( kHalf ); isRep0Long.fill( kHalf );
            isRep.fill( kHalf ); isRepG0.fill( kHalf ); isRepG1.fill( kHalf ); isRepG2.fill( kHalf );
            for ( auto& t : posSlot ) t.fill( kHalf );
            posDecoders.fill( kHalf ); align.fill( kHalf );
            LengthDecoder lenDecoder, repLenDecoder;

            const size_t total = out.size();
            size_t pos = 0;
            uint32_t rep0 = 0, rep1 = 0, rep2 = 0, rep3 = 0;
            uint32_t state = 0;
            while ( pos < total )
            {
                if ( !rc.ok ) return false;
                const uint32_t posState = uint32_t( pos ) & ( ( 1u << pb ) - 1 );
                if ( rc.Bit( isMatch[ ( state << 4 ) + posState ] ) == 0 )
                {
                    // A literal, coded against the byte a match would have given when one just ended.
                    const uint32_t prev = pos ? out[ pos - 1 ] : 0;
                    const uint32_t litState = ( ( uint32_t( pos ) & ( ( 1u << lp ) - 1 ) ) << lc ) + ( prev >> ( 8 - lc ) );
                    uint16_t* probs = &literal[ size_t( 0x300 ) * litState ];
                    uint32_t symbol = 1;
                    if ( state >= 7 )
                    {
                        if ( rep0 >= pos ) return false;
                        uint32_t matchByte = out[ pos - rep0 - 1 ];
                        do
                        {
                            const uint32_t matchBit = ( matchByte >> 7 ) & 1;
                            matchByte <<= 1;
                            const uint32_t bit = rc.Bit( probs[ ( ( 1 + matchBit ) << 8 ) + symbol ] );
                            symbol = ( symbol << 1 ) | bit;
                            if ( matchBit != bit ) break;
                        } while ( symbol < 0x100 );
                    }
                    while ( symbol < 0x100 ) symbol = ( symbol << 1 ) | rc.Bit( probs[ symbol ] );
                    out[ pos++ ] = uint8_t( symbol );
                    state = state < 4 ? 0 : ( state < 10 ? state - 3 : state - 6 );
                    continue;
                }
                uint32_t len;
                if ( rc.Bit( isRep[ state ] ) != 0 )
                {
                    if ( pos == 0 ) return false;
                    if ( rc.Bit( isRepG0[ state ] ) == 0 )
                    {
                        if ( rc.Bit( isRep0Long[ ( state << 4 ) + posState ] ) == 0 )
                        {
                            state = state < 7 ? 9 : 11;
                            if ( rep0 >= pos ) return false;
                            out[ pos ] = out[ pos - rep0 - 1 ];
                            pos++;
                            continue;
                        }
                    }
                    else
                    {
                        uint32_t dist;
                        if ( rc.Bit( isRepG1[ state ] ) == 0 ) dist = rep1;
                        else
                        {
                            if ( rc.Bit( isRepG2[ state ] ) == 0 ) dist = rep2;
                            else { dist = rep3; rep3 = rep2; }
                            rep2 = rep1;
                        }
                        rep1 = rep0;
                        rep0 = dist;
                    }
                    len = repLenDecoder.Decode( rc, posState );
                    state = state < 7 ? 8 : 11;
                }
                else
                {
                    rep3 = rep2; rep2 = rep1; rep1 = rep0;
                    len = lenDecoder.Decode( rc, posState );
                    state = state < 7 ? 7 : 10;
                    const uint32_t slot = rc.Tree( posSlot[ len < 4 ? len : 3 ].data(), 6 );
                    if ( slot < 4 ) rep0 = slot;
                    else
                    {
                        const int bits = int( ( slot >> 1 ) - 1 );
                        rep0 = ( 2 | ( slot & 1 ) ) << bits;
                        if ( slot < uint32_t( kEndPosModel ) ) rep0 += rc.ReverseTree( posDecoders.data() + rep0 - slot, bits );
                        else
                        {
                            rep0 += rc.Direct( bits - 4 ) << 4;
                            rep0 += rc.ReverseTree( align.data(), 4 );
                        }
                    }
                    if ( rep0 == 0xFFFFFFFFu ) return false;   // the end mark, before all of it was there
                }
                if ( rep0 >= pos ) return false;
                len += 2;
                if ( len > total - pos ) return false;
                for ( const uint8_t* from = out.data() + pos - rep0 - 1; len > 0; len-- ) out[ pos++ ] = *from++;
            }
            return rc.ok;
        }
    }

    bool IsPackedLump( const uint8_t* data, size_t size )
    {
        return size >= kHeader && std::memcmp( data, "LZMA", 4 ) == 0;
    }

    bool UnpackLump( const uint8_t* data, size_t size, size_t maxSize, std::vector<uint8_t>& out )
    {
        out.clear();
        if ( !IsPackedLump( data, size ) ) return false;
        const size_t unpacked = U32( data + 4 ), packed = U32( data + 8 );
        const uint32_t props = data[ 12 ];
        if ( unpacked > maxSize || packed > size - kHeader || props >= 9 * 5 * 5 ) return false;
        const int lc = int( props % 9 ), lp = int( props / 9 % 5 ), pb = int( props / 45 );
        if ( lc + lp > 12 ) return false;
        out.resize( unpacked );
        if ( unpacked && !Decode( data + kHeader, packed, lc, lp, pb, out ) ) { out.clear(); return false; }
        return true;
    }
}
