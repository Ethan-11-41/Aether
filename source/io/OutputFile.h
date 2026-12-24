// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#pragma once

#include <memory>

#include <juce_core/juce_core.h>

namespace aether
{

/** A file that's being written, and that tells in the end whether all of it arrived on the disk.

    JUCE's own file stream isn't enough for that when the disk is full:
    - What's still in its buffer goes to the disk when it's closed, and a write that fitted only
      partly isn't an error to it. So this looks whether the last byte written is really there.
    - After an error it refuses to write anything but repeated bytes, which wipes the start of a WAV
      file when its header is updated. After an error, this one leaves the file alone.

    Usage: write to a stream from createStream() (JUCE's audio writers want one to own), let go of
    it, and call close().
*/
class OutputFile final
{
public:
    /** Opens the file, creating it if needed (an existing one is written on at its end). */
    explicit OutputFile (const juce::File& fileToWrite);

    /** With another stream into the file (the tests pretend that the disk is full). */
    OutputFile (const juce::File& fileToWrite, std::unique_ptr<juce::OutputStream> streamToUse);

    ~OutputFile();

    bool isOpen() const noexcept           { return stream != nullptr; }

    /** What the system said if it couldn't be opened. */
    juce::String whyNotOpen() const        { return openError; }

    /** A stream that writes to this file, which must outlive it. */
    std::unique_ptr<juce::OutputStream> createStream();

    /** Closes the file. True if everything that was written is in it. */
    bool close();

private:
    class Stream;

    const juce::File file;
    std::unique_ptr<juce::OutputStream> stream;
    juce::int64 end = 0;   // one past the last byte written
    bool failed = false;
    juce::String openError;

    JUCE_DECLARE_NON_COPYABLE (OutputFile)
};

/** True if the file has at least `size` bytes, found out by reading the last of them. */
bool hasBytes (juce::FileInputStream& in, juce::int64 size);

/** Copies a file (over an existing one, if there is one). If not all of it arrived, it returns false
    and leaves no copy. */
bool copyWhole (const juce::File& from, const juce::File& to);

/** Copies everything in a folder into another one. Returns the first file that couldn't be copied (and
    stops there), or an empty File if all is well. */
juce::File copyFolder (const juce::File& from, const juce::File& to);

} // namespace aether
