// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// A fake sound card for the tests, so they run on any computer. It has a working output, a
// working microphone and a "broken" microphone that always refuses to open (like a built-in mic
// in Windows Exclusive Mode).
#pragma once

#include <cmath>
#include <map>
#include <memory>
#include <utility>

#include <juce_audio_devices/juce_audio_devices.h>

#include "devices/AudioDeviceService.h"

namespace aether::test
{
    inline const juce::String fakeTypeName = "Fake Exclusive Mode";

    /** What's plugged into the pretend computer. */
    struct FakeSockets
    {
        juce::StringArray inputs, outputs;
        juce::StringArray notReady;                  // these don't open (yet)
        std::map<juce::String, int> timesUnplugged;
        int timesOpened = 0;
    };

    class FakeDevice final : public juce::AudioIODevice
    {
    public:
        FakeDevice (const juce::String& outputNameToUse, const juce::String& inputNameToUse,
                    const juce::String& typeNameToUse = fakeTypeName, double onlyRate = 0.0,
                    std::shared_ptr<FakeSockets> socketsToUse = {})
            : AudioIODevice (outputNameToUse.isNotEmpty() ? outputNameToUse : inputNameToUse, typeNameToUse),
              outputName (outputNameToUse), inputName (inputNameToUse), requiredRate (onlyRate), sockets (std::move (socketsToUse))
        {
            if (sockets != nullptr)
            {
                outputUnpluggings = sockets->timesUnplugged[outputName];
                inputUnpluggings = sockets->timesUnplugged[inputName];
            }
        }

        /** Whether sound gets out and in. As on Windows, a device that was unplugged is dead for
            whoever has it open, also once it's plugged in again, until it's opened anew. */
        bool outputWorks() const   { return opened && outputName.isNotEmpty() && sockets->timesUnplugged[outputName] == outputUnpluggings; }
        bool inputWorks() const    { return opened && inputName.isNotEmpty() && sockets->timesUnplugged[inputName] == inputUnpluggings; }
        const juce::String& getInputName() const   { return inputName; }

        juce::StringArray getOutputChannelNames() override   { return { "Left", "Right" }; }
        juce::StringArray getInputChannelNames() override    { return inputName.isEmpty() ? juce::StringArray() : juce::StringArray { "In 1", "In 2" }; }
        juce::Array<double> getAvailableSampleRates() override   { return { 44100.0, 48000.0 }; }
        juce::Array<int> getAvailableBufferSizes() override      { return { 128, 256, 480 }; }
        int getDefaultBufferSize() override                      { return 480; }

        juce::String open (const juce::BigInteger& ins, const juce::BigInteger& outs, double rate, int bufferSize) override
        {
            if (sockets != nullptr)
            {
                ++sockets->timesOpened;

                if (sockets->notReady.contains (inputName) || sockets->notReady.contains (outputName))
                {
                    lastError = "The device isn't ready!";
                    return lastError;
                }
            }

            if (inputName == "Broken Mic")
            {
                lastError = "Couldn't open the input device!";
                return lastError;
            }

            // Like a USB microphone in Exclusive Mode: it only works in mono.
            if (inputName == "Mono Mic" && ins.getHighestBit() > 0)
            {
                lastError = "Unsupported format!";
                return lastError;
            }

            if (requiredRate > 0.0 && std::abs (rate - requiredRate) > 0.5)
            {
                lastError = "This sample rate isn't supported!";
                return lastError;
            }

            activeInputs = ins;
            activeOutputs = outs;
            sampleRate = rate;
            blockSize = bufferSize;
            opened = true;
            return {};
        }

        void close() override                                { stop(); opened = false; }
        bool isOpen() override                               { return opened; }

        void start (juce::AudioIODeviceCallback* callbackToUse) override
        {
            callback = callbackToUse;
            playing = true;
            if (callback != nullptr)
                callback->audioDeviceAboutToStart (this);
        }

        void stop() override
        {
            if (std::exchange (playing, false) && callback != nullptr)
                callback->audioDeviceStopped();
        }

        bool isPlaying() override                            { return playing; }
        /** The sound card asks for its next block. `level` is what the microphone hears (nothing
            arrives from one that's dead). */
        void runBlock (float level)
        {
            if (! playing || callback == nullptr)
                return;

            const auto numIns = activeInputs.countNumberOfSetBits(), numOuts = activeOutputs.countNumberOfSetBits();
            juce::AudioBuffer<float> ins (juce::jmax (1, numIns), blockSize), outs (juce::jmax (1, numOuts), blockSize);

            for (int ch = 0; ch < ins.getNumChannels(); ++ch)
                juce::FloatVectorOperations::fill (ins.getWritePointer (ch), inputWorks() ? level : 0.0f, blockSize);

            callback->audioDeviceIOCallbackWithContext (ins.getArrayOfReadPointers(), numIns, outs.getArrayOfWritePointers(), numOuts,
                                                        blockSize, {});
        }

        juce::String getLastError() override                 { return lastError; }
        int getCurrentBufferSizeSamples() override           { return blockSize; }
        double getCurrentSampleRate() override               { return sampleRate; }
        int getCurrentBitDepth() override                    { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
        juce::BigInteger getActiveInputChannels() const override  { return activeInputs; }
        int getOutputLatencyInSamples() override             { return 2 * blockSize; }
        int getInputLatencyInSamples() override              { return blockSize; }

    private:
        juce::String outputName, inputName, lastError;
        double requiredRate = 0.0;   // if set, every other rate fails (like some devices in Exclusive Mode)
        std::shared_ptr<FakeSockets> sockets;
        int outputUnpluggings = 0, inputUnpluggings = 0;
        juce::AudioIODeviceCallback* callback = nullptr;
        juce::BigInteger activeInputs, activeOutputs;
        double sampleRate = 48000.0;
        int blockSize = 480;
        bool opened = false, playing = false;
    };

    class FakeDeviceType final : public juce::AudioIODeviceType
    {
    public:
        explicit FakeDeviceType (juce::StringArray inputsToOffer = { "Mic", "Broken Mic" },
                                 const juce::String& name = fakeTypeName, double onlyRate = 0.0)
            : AudioIODeviceType (name), requiredRate (onlyRate)
        {
            sockets->inputs = std::move (inputsToOffer);
            sockets->outputs = { "Speakers" };
        }

        FakeSockets& getSockets()   { return *sockets; }

        void unplug (const juce::StringArray& names)
        {
            for (const auto& name : names)
            {
                sockets->inputs.removeString (name);
                sockets->outputs.removeString (name);
                ++sockets->timesUnplugged[name];
            }

            callDeviceChangeListeners();   // as the real ones do when Windows says so
        }

        void plugIn (const juce::StringArray& outputs, const juce::StringArray& inputs)
        {
            sockets->outputs.addArray (outputs);
            sockets->inputs.addArray (inputs);
            callDeviceChangeListeners();
        }

        void scanForDevices() override {}
        juce::StringArray getDeviceNames (bool wantInputNames) const override
        {
            return wantInputNames ? sockets->inputs : sockets->outputs;
        }
        int getDefaultDeviceIndex (bool) const override                      { return 0; }
        int getIndexOfDevice (juce::AudioIODevice* d, bool asInput) const override
        {
            return d == nullptr ? -1 : getDeviceNames (asInput).indexOf (d->getName());
        }
        bool hasSeparateInputsAndOutputs() const override                    { return true; }
        juce::AudioIODevice* createDevice (const juce::String& out, const juce::String& in) override
        {
            return new FakeDevice (out, in, getTypeName(), requiredRate, sockets);
        }

    private:
        std::shared_ptr<FakeSockets> sockets = std::make_shared<FakeSockets>();
        double requiredRate = 0.0;
    };

    /** Pretend MIDI keyboards, which behave as the real ones do through JUCE's device manager: one
        that's unplugged stays "open" but dead (also when it's plugged in again) until it's closed,
        and one that another program is using doesn't open. */
    struct FakeKeyboards
    {
        juce::Array<juce::MidiDeviceInfo> plugged;
        juce::StringArray inUseElsewhere;               // identifiers
        std::map<juce::String, bool> connections;       // the open ones, by identifier: false if dead

        void plugIn (const juce::MidiDeviceInfo& keyboard)   { plugged.addIfNotAlreadyThere (keyboard); }

        void unplug (const juce::MidiDeviceInfo& keyboard)
        {
            plugged.removeAllInstancesOf (keyboard);
            if (const auto c = connections.find (keyboard.identifier); c != connections.end())
                c->second = false;
        }

        /** Whether playing it reaches Aether. */
        bool works (const juce::MidiDeviceInfo& keyboard) const
        {
            const auto c = connections.find (keyboard.identifier);
            return c != connections.end() && c->second;
        }

        AudioDeviceService::MidiPorts ports()
        {
            return { [this] { return plugged; },
                     [this] (const juce::String& identifier) { return connections.count (identifier) > 0; },
                     [this] (const juce::String& identifier, bool open)
                     {
                         if (! open)
                             connections.erase (identifier);
                         else if (! inUseElsewhere.contains (identifier))
                             for (const auto& keyboard : plugged)
                                 if (keyboard.identifier == identifier)
                                     connections.try_emplace (identifier, true);
                     } };
        }
    };

    inline AudioDeviceService::DeviceTypeList fakeTypes (juce::StringArray inputs = { "Mic", "Broken Mic" })
    {
        AudioDeviceService::DeviceTypeList list;
        list.push_back (std::make_unique<FakeDeviceType> (std::move (inputs)));
        return list;
    }
}
