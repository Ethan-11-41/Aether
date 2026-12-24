// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <juce_core/juce_core.h>

#if JUCE_LINUX

#include <csignal>

#include <sys/resource.h>

namespace aether
{

/** While this exists, no file can grow past `bytes`: for a program, that's just like a full disk.
    (Only Linux can do this. What the tests check with it is the same code on Windows.) */
struct FullDisk
{
    explicit FullDisk (juce::int64 bytes)
    {
        getrlimit (RLIMIT_FSIZE, &before);
        auto limit = before;
        limit.rlim_cur = (rlim_t) bytes;
        setrlimit (RLIMIT_FSIZE, &limit);
    }

    ~FullDisk()
    {
        setrlimit (RLIMIT_FSIZE, &before);
        std::signal (SIGXFSZ, handler);
    }

    void (*handler) (int) = std::signal (SIGXFSZ, SIG_IGN);   // (or the system would end the program)
    rlimit before {};
};

} // namespace aether

#endif
