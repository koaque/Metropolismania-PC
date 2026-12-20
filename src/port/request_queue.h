// The disc and memory card request queues (file.cpp, mcqueue.cpp) are rings of 64 slots; a request is known by its slot.

#pragma once

#include <cstdint>

namespace mm
{
    inline constexpr int32_t kRequestSlots = 64;
    inline constexpr int32_t kNotIssued = 0, kIssued = 1; // a request's state

    // A request is done once it is not between the queue head and tail any more (scanning back from the head, wrapping at 64
    // slots); an empty queue has everything done.
    inline int requestDone(int32_t head, int32_t tail, int request)
    {
        if (head == tail)
            return 1;
        for (int32_t i = head; i != tail;)
        {
            if (i == request)
                return 1;
            if (--i < 0)
                i = kRequestSlots - 1;
        }
        return 0;
    }
}
