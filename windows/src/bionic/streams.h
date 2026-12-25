// streams.h -- a guest's FILE (streams.cpp), for the scanf family (scanf.cpp), which reads it byte by byte.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include <windows.h>

#include "winapk/guest_abi.h"

namespace winapk::bionic {

using StreamRead = int(WINAPK_GUEST_ABI*)(void* cookie, char* buf, int n);
using StreamWrite = int(WINAPK_GUEST_ABI*)(void* cookie, const char* buf, int n);
using StreamSeek = int64_t(WINAPK_GUEST_ABI*)(void* cookie, int64_t offset, int whence);
using StreamClose = int(WINAPK_GUEST_ABI*)(void* cookie);

// What a guest's FILE* points at: nothing in it is the guest's to look at (Bionic's FILE is opaque since API 23).
struct Stream {
    Stream();
    ~Stream();
    Stream(const Stream&) = delete;
    Stream& operator=(const Stream&) = delete;

    bool open = false;
    bool can_read = false, can_write = false;
    bool reading = false, writing = false;  // neither: a stream for both that has done nothing yet
    bool eof = false, error = false;
    bool append = false;  // O_APPEND the descriptor could not be given (fdopen)
    enum Buffering : uint8_t { kFull, kLine, kNone } buffering = kFull;
    bool caller_locks = false;  // __fsetlocking
    int wide = 0;               // fwide
    int fd = -1;
    int child_status = -1;  // popen's child has ended with this

    uint8_t* base = nullptr;  // the buffer: made at the first use, or setvbuf's
    size_t size = 0;
    bool own_buffer = false;
    uint8_t one[1];
    uint8_t* at = nullptr;       // the next byte to read, or where the next one written goes
    size_t ahead = 0;            // read, and not taken yet
    std::vector<uint8_t> back;   // ungetc's, the last of them the next to read
    std::string line;            // fgetln's

    void* cookie = nullptr;
    StreamRead read = nullptr;
    StreamWrite write = nullptr;
    StreamSeek seek = nullptr;
    StreamClose close = nullptr;

    CRITICAL_SECTION lock;
};

// The guest's FILE* as ours: __sF's three are addresses only.
Stream* stream_of(void* guest_file);
class StreamLock {
public:
    explicit StreamLock(Stream* s) : stream_(s), locked_(!s->caller_locks) {
        if (locked_) EnterCriticalSection(&s->lock);
    }
    ~StreamLock() {
        if (locked_) LeaveCriticalSection(&stream_->lock);
    }
    StreamLock(const StreamLock&) = delete;
    StreamLock& operator=(const StreamLock&) = delete;

private:
    Stream* stream_;
    bool locked_;
};

// Under its lock. The next byte, -1 at the end or an error (which the stream's flags tell apart); one put back.
bool stream_refill(Stream* s);
inline int stream_get(Stream* s) {
    if (s->back.empty() && s->ahead == 0 && !stream_refill(s)) return -1;
    if (!s->back.empty()) {
        const int c = s->back.back();
        s->back.pop_back();
        return c;
    }
    --s->ahead;
    return *s->at++;
}
int stream_unget(Stream* s, int c);
// The same for a character of UTF-8, 0xffffffff for none; bytes that are not UTF-8 are EILSEQ and an error.
uint32_t stream_get_wide(Stream* s);
bool stream_unget_wide(Stream* s, uint32_t c);
// `text` as a stream to read, as sscanf reads it.
void stream_over(Stream* s, const char* text, size_t n);

}  // namespace winapk::bionic
