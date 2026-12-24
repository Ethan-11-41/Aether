// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "OutputFile.h"

#include <algorithm>

namespace aether
{

/** Passes everything on to the file's stream, and notes how far it got. */
class OutputFile::Stream final : public juce::OutputStream
{
public:
    explicit Stream (OutputFile& fileToWrite) : owner (fileToWrite) {}

    void flush() override                                              { owner.stream->flush(); }
    bool setPosition (juce::int64 newPosition) override                { return owner.stream->setPosition (newPosition); }
    juce::int64 getPosition() override                                 { return owner.stream->getPosition(); }

    bool write (const void* data, size_t numBytes) override
    {
        return ! owner.failed && note (owner.stream->write (data, numBytes));
    }

    bool writeRepeatedByte (juce::uint8 byte, size_t count) override
    {
        return ! owner.failed && note (owner.stream->writeRepeatedByte (byte, count));
    }

private:
    bool note (bool ok)
    {
        owner.failed = ! ok;
        owner.end = std::max (owner.end, owner.stream->getPosition());
        return ok;
    }

    OutputFile& owner;
};

OutputFile::OutputFile (const juce::File& fileToWrite) : file (fileToWrite)
{
    auto fileStream = std::make_unique<juce::FileOutputStream> (file);

    if (fileStream->failedToOpen())
    {
        openError = fileStream->getStatus().getErrorMessage();
        failed = true;
        return;
    }

    stream = std::move (fileStream);
}

OutputFile::OutputFile (const juce::File& fileToWrite, std::unique_ptr<juce::OutputStream> streamToUse)
    : file (fileToWrite), stream (std::move (streamToUse))
{
}

OutputFile::~OutputFile() = default;

std::unique_ptr<juce::OutputStream> OutputFile::createStream()
{
    jassert (isOpen());
    return std::make_unique<Stream> (*this);
}

bool OutputFile::close()
{
    if (stream != nullptr)
    {
        // Going elsewhere writes what's left in the stream's buffer. The file is looked at before it's
        // closed: a virus scanner may want it to itself for a moment after that.
        stream->setPosition (0);
        {
            juce::FileInputStream in (file);
            failed = failed || ! in.openedOk() || ! hasBytes (in, end);
        }
        stream = nullptr;
    }

    return ! failed;
}

bool hasBytes (juce::FileInputStream& in, juce::int64 size)
{
    // (Not File::getSize(): on a network drive, that can be a moment behind.)
    char last = 0;
    return size <= 0 || (in.setPosition (size - 1) && in.read (&last, 1) == 1);
}

bool copyWhole (const juce::File& from, const juce::File& to)
{
    if (! from.existsAsFile())
        return false;

    if (from.copyFileTo (to))
        if (juce::FileInputStream copy (to); copy.openedOk() && hasBytes (copy, from.getSize()))
            return true;

    to.deleteFile();
    return false;
}

juce::File copyFolder (const juce::File& from, const juce::File& to)
{
    if (! to.createDirectory())
        return from;

    for (const auto& f : from.findChildFiles (juce::File::findFiles, false))
        if (! copyWhole (f, to.getChildFile (f.getFileName())))
            return f;

    for (const auto& f : from.findChildFiles (juce::File::findDirectories, false))
        if (const auto failed = copyFolder (f, to.getChildFile (f.getFileName())); failed != juce::File())
            return failed;

    return {};
}

} // namespace aether
