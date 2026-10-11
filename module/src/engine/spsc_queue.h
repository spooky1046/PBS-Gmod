#pragma once

// Fixed-capacity single-producer / single-consumer queue. The game thread pushes commands,
// the audio thread pops them. No locks and no allocation after construction, so the audio
// thread never blocks on the game thread.

#include <array>
#include <atomic>
#include <cstddef>

// The head and tail counters sit on separate cache lines on purpose (C4324 is expected).
#pragma warning( push )
#pragma warning( disable : 4324 )

namespace pbs
{
    template <typename T, size_t Capacity>
    class SpscQueue
    {
        static_assert( ( Capacity & ( Capacity - 1 ) ) == 0, "Capacity must be a power of two" );

    public:
        // Producer side. Returns false when full (the caller decides what to drop).
        bool Push( const T& item )
        {
            const size_t head = m_head.load( std::memory_order_relaxed );
            const size_t tail = m_tail.load( std::memory_order_acquire );
            if ( head - tail == Capacity ) return false;
            m_items[ head & ( Capacity - 1 ) ] = item;
            m_head.store( head + 1, std::memory_order_release );
            return true;
        }

        // Consumer side.
        bool Pop( T& out )
        {
            const size_t tail = m_tail.load( std::memory_order_relaxed );
            const size_t head = m_head.load( std::memory_order_acquire );
            if ( head == tail ) return false;
            out = m_items[ tail & ( Capacity - 1 ) ];
            m_tail.store( tail + 1, std::memory_order_release );
            return true;
        }

        size_t SizeApprox() const
        {
            return m_head.load( std::memory_order_acquire ) - m_tail.load( std::memory_order_acquire );
        }

    private:
        std::array<T, Capacity> m_items{};
        alignas( 64 ) std::atomic<size_t> m_head{ 0 };
        alignas( 64 ) std::atomic<size_t> m_tail{ 0 };
    };
}

#pragma warning( pop )
