// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
//
// Tests for AudioDeviceService using a fake sound card, so they run on any computer.
// The fake has a working output, a working microphone and a "broken" microphone that always
// refuses to open (like a built-in mic in Windows Exclusive Mode).

#include <cmath>

#include <catch2/catch_test_macros.hpp>

#include <juce_events/juce_events.h>

#include "FakeAudioDevice.h"
#include "devices/AudioDeviceService.h"
#include "engine/AudioEngine.h"
#include "engine/Recorder.h"
#include "engine/TimelineSync.h"
#include "io/AudioImport.h"
#include "model/ClipEdits.h"
#include "model/EditCommands.h"
#include "model/MidiClips.h"
#include "model/Project.h"
#include "model/Recording.h"

using aether::AudioDeviceService;
using namespace aether::test;

namespace
{

    /** Runs deferred work immediately instead of posting it to the message thread. */
    void runImmediately (AudioDeviceService& service)
    {
        service.setDeferredRunner ([] (std::function<void()> work) { work(); });
    }

    juce::AudioDeviceManager::AudioDeviceSetup setupWithInput (AudioDeviceService& service, const juce::String& input)
    {
        auto setup = service.getDeviceManager().getAudioDeviceSetup();
        setup.inputDeviceName = input;
        setup.useDefaultInputChannels = true;
        return setup;
    }
}

TEST_CASE ("The audio device opens at start-up, and the user's choice is saved and restored", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;

    {
        AudioDeviceService service (settings, fakeTypes());

        REQUIRE (service.getDeviceManager().getCurrentAudioDevice() != nullptr);
        CHECK (service.getStartupError().isEmpty());
        CHECK (service.getProblemMessage().isEmpty());
        CHECK (service.describeCurrentDevice().contains ("Speakers"));

        const auto latency = service.getLatencyInfo();
        CHECK (latency.isValid());
        CHECK (latency.sampleRate > 0.0);

        // Nothing is saved until the user actually chooses something (defaults are picked fresh each time).
        auto setup = service.getDeviceManager().getAudioDeviceSetup();
        setup.bufferSize = 256;
        REQUIRE (service.getDeviceManager().setAudioDeviceSetup (setup, true).isEmpty());
    }

    // Saved when the service shuts down...
    REQUIRE (settings.getXmlValue (AudioDeviceService::settingsKey) != nullptr);

    // ...and used again next time.
    AudioDeviceService reopened (settings, fakeTypes());
    REQUIRE (reopened.getDeviceManager().getCurrentAudioDevice() != nullptr);
    CHECK (reopened.getDeviceManager().getCurrentAudioDevice()->getCurrentBufferSizeSamples() == 256);
}

TEST_CASE ("A device that fails to open is replaced by the last working setting", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, fakeTypes());
    runImmediately (service);
    auto& manager = service.getDeviceManager();

    // Pick the working microphone first: that becomes the "last working" setting.
    REQUIRE (manager.setAudioDeviceSetup (setupWithInput (service, "Mic"), true).isEmpty());
    service.handleDeviceChange();
    REQUIRE (manager.getCurrentAudioDevice() != nullptr);

    // Now the broken one: JUCE closes everything and reports an error...
    const auto error = manager.setAudioDeviceSetup (setupWithInput (service, "Broken Mic"), true);
    CHECK (error.isNotEmpty());
    CHECK (manager.getCurrentAudioDevice() == nullptr);

    // ...and Aether puts the working setting back and explains why.
    service.handleDeviceChange();

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getAudioDeviceSetup().inputDeviceName == "Mic");
    CHECK (manager.getAudioDeviceSetup().outputDeviceName == "Speakers");
    CHECK (service.getProblemMessage().contains ("went back to your previous settings"));
    CHECK (service.getProblemMessage().contains ("Exclusive Mode"));

    service.dismissProblemMessage();
    CHECK (service.getProblemMessage().isEmpty());
}

TEST_CASE ("A working device change is remembered as the new fallback", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, fakeTypes());
    runImmediately (service);
    auto& manager = service.getDeviceManager();

    auto setup = manager.getAudioDeviceSetup();
    setup.bufferSize = 128;
    REQUIRE (manager.setAudioDeviceSetup (setup, true).isEmpty());
    service.handleDeviceChange();

    manager.setAudioDeviceSetup (setupWithInput (service, "Broken Mic"), true);
    service.handleDeviceChange();

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDevice()->getCurrentBufferSizeSamples() == 128);
}

TEST_CASE ("If nothing ever worked, Aether does not keep retrying", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;

    // The only microphone is broken, so even the start-up device fails to open.
    AudioDeviceService service (settings, fakeTypes ({ "Broken Mic" }));
    int deferredCalls = 0;
    service.setDeferredRunner ([&] (std::function<void()> work) { ++deferredCalls; work(); });

    CHECK (service.getDeviceManager().getCurrentAudioDevice() == nullptr);
    CHECK (service.getStartupError().isNotEmpty());

    service.handleDeviceChange();
    service.handleDeviceChange();
    CHECK (deferredCalls == 0);
}

TEST_CASE ("Device problems are explained in plain language for each driver type", "[devices]")
{
    const auto exclusive = AudioDeviceService::explainOpenFailure ("Windows Audio (Exclusive Mode)", "Windows Audio");
    CHECK (exclusive.contains ("Allow applications to take exclusive control"));

    const auto asio = AudioDeviceService::explainOpenFailure ("ASIO", "Windows Audio");
    CHECK (asio.contains ("ASIO driver"));

    const auto shared = AudioDeviceService::explainOpenFailure ("Windows Audio", "Windows Audio");
    CHECK (shared.contains ("went back to your previous settings"));
}

TEST_CASE ("Latency shows when there is no input", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, fakeTypes());
    auto& manager = service.getDeviceManager();

    REQUIRE (manager.setAudioDeviceSetup (setupWithInput (service, {}), true).isEmpty());

    const auto latency = service.getLatencyInfo();
    CHECK (latency.isValid());
    CHECK_FALSE (latency.hasInput);
    CHECK (latency.hasOutput);
    CHECK (latency.inputLatencySamples == 0);
}

TEST_CASE ("A measured latency is remembered for exactly the setting it was measured with", "[devices][latency]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, fakeTypes());
    REQUIRE (service.getDeviceManager().getCurrentAudioDevice() != nullptr);

    auto latency = service.getLatencyInfo();
    CHECK (latency.measuredRoundTripSamples == -1);
    CHECK (latency.recordingCorrectionSamples() == latency.roundTripSamples());   // the driver's figure until measured

    service.setMeasuredRoundTrip (1234);
    CHECK (service.getLatencyInfo().measuredRoundTripSamples == 1234);
    CHECK (service.getLatencyInfo().recordingCorrectionSamples() == 1234);

    // Another buffer size has its own (unmeasured) latency...
    const auto originalBuffer = service.getDeviceManager().getCurrentAudioDevice()->getCurrentBufferSizeSamples();
    auto setup = service.getDeviceManager().getAudioDeviceSetup();
    setup.bufferSize = originalBuffer == 256 ? 128 : 256;   // sizes the test device offers
    REQUIRE (service.getDeviceManager().setAudioDeviceSetup (setup, true).isEmpty());
    CHECK (service.getLatencyInfo().measuredRoundTripSamples == -1);

    // ...and going back finds the measurement again.
    setup.bufferSize = originalBuffer;
    REQUIRE (service.getDeviceManager().setAudioDeviceSetup (setup, true).isEmpty());
    CHECK (service.getLatencyInfo().measuredRoundTripSamples == 1234);

    service.setMeasuredRoundTrip (-1);
    CHECK (service.getLatencyInfo().measuredRoundTripSamples == -1);
}

namespace
{
    /** Two drivers, like "Windows Audio" and its Exclusive Mode. */
    AudioDeviceService::DeviceTypeList sharedAndExclusive (juce::StringArray exclusiveInputs, double exclusiveOnlyRate = 0.0)
    {
        AudioDeviceService::DeviceTypeList list;
        list.push_back (std::make_unique<FakeDeviceType> (juce::StringArray { "Mic" }, "Fake Shared"));
        list.push_back (std::make_unique<FakeDeviceType> (std::move (exclusiveInputs), "Fake Exclusive", exclusiveOnlyRate));
        return list;
    }
}

TEST_CASE ("Switching driver drops a microphone that can't be used in that mode", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Broken Mic" }));
    runImmediately (service);
    auto& manager = service.getDeviceManager();
    REQUIRE (manager.getCurrentAudioDeviceType() == "Fake Shared");

    service.switchDriverType ("Fake Exclusive");

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Exclusive");
    CHECK (manager.getAudioDeviceSetup().inputDeviceName.isEmpty());
    CHECK (service.getProblemMessage().contains ("Broken Mic"));
    CHECK (service.getProblemMessage().contains ("nothing can be recorded"));
}

TEST_CASE ("Switching driver tries another sample rate if the device needs one", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Mic" }, 44100.0));
    runImmediately (service);
    auto& manager = service.getDeviceManager();
    REQUIRE (manager.getCurrentAudioDevice()->getCurrentSampleRate() == 48000.0);

    service.switchDriverType ("Fake Exclusive");

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Exclusive");
    CHECK (manager.getCurrentAudioDevice()->getCurrentSampleRate() == 44100.0);
    CHECK (manager.getAudioDeviceSetup().inputDeviceName == "Mic");   // the microphone still works
    CHECK (service.getProblemMessage().contains ("44.1 kHz"));
}

TEST_CASE ("Switching driver goes back to the previous one if nothing works", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Mic" }, 32000.0));   // a rate Aether never tries
    runImmediately (service);
    auto& manager = service.getDeviceManager();
    service.handleDeviceChange();   // remember the working shared setting

    service.switchDriverType ("Fake Exclusive");

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Shared");
    CHECK (service.getProblemMessage().contains ("went back to your previous settings"));
}

TEST_CASE ("Switching to a driver that works needs no explanation", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Mic" }));
    runImmediately (service);

    service.switchDriverType ("Fake Exclusive");

    CHECK (service.getDeviceManager().getCurrentAudioDeviceType() == "Fake Exclusive");
    CHECK (service.getDeviceManager().getAudioDeviceSetup().inputDeviceName == "Mic");
    CHECK (service.getProblemMessage().isEmpty());
}

TEST_CASE ("Switching driver keeps \"no microphone\" if that was chosen", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Mic" }));
    runImmediately (service);
    auto& manager = service.getDeviceManager();

    auto setup = manager.getAudioDeviceSetup();
    setup.inputDeviceName = {};
    REQUIRE (manager.setAudioDeviceSetup (setup, true).isEmpty());

    service.switchDriverType ("Fake Exclusive");

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Exclusive");
    CHECK (manager.getAudioDeviceSetup().inputDeviceName.isEmpty());   // JUCE alone would add the default microphone
    CHECK (service.getProblemMessage().isEmpty());
}

TEST_CASE ("A microphone that only works in mono in Exclusive Mode is opened in mono", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService service (settings, sharedAndExclusive ({ "Mono Mic" }));
    runImmediately (service);
    auto& manager = service.getDeviceManager();

    // A microphone is chosen in the shared driver ("Mic"); in Exclusive Mode the same microphone is
    // called "Mono Mic" here, and Aether picks it as the default input.
    auto setup = manager.getAudioDeviceSetup();
    setup.inputDeviceName = "Mic";
    REQUIRE (manager.setAudioDeviceSetup (setup, true).isEmpty());

    service.switchDriverType ("Fake Exclusive");

    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Exclusive");
    CHECK (manager.getAudioDeviceSetup().inputDeviceName == "Mono Mic");
    CHECK (manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() == 1);
    CHECK (service.getProblemMessage().isEmpty());   // nothing lost, nothing to explain

    // Choosing it again in the panel's way (stereo asked for) also falls back to mono.
    auto again = manager.getAudioDeviceSetup();
    again.useDefaultInputChannels = false;
    again.inputChannels.setRange (0, 2, true);
    CHECK (service.applySetup (again).isEmpty());
    CHECK (manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() == 1);
}

TEST_CASE ("Going back from Exclusive Mode opens the microphone in stereo again", "[devices]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    AudioDeviceService::DeviceTypeList types;
    types.push_back (std::make_unique<FakeDeviceType> (juce::StringArray { "Mic" }, "Fake Shared"));
    types.push_back (std::make_unique<FakeDeviceType> (juce::StringArray { "Mono Mic" }, "Fake Exclusive"));
    AudioDeviceService service (settings, std::move (types));
    runImmediately (service);
    auto& manager = service.getDeviceManager();

    auto setup = manager.getAudioDeviceSetup();
    setup.inputDeviceName = "Mic";
    REQUIRE (manager.setAudioDeviceSetup (setup, true).isEmpty());
    REQUIRE (manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() == 2);

    service.switchDriverType ("Fake Exclusive");
    REQUIRE (manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() == 1);   // mono there

    service.switchDriverType ("Fake Shared");
    REQUIRE (manager.getCurrentAudioDevice() != nullptr);
    CHECK (manager.getCurrentAudioDeviceType() == "Fake Shared");
    CHECK (manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits() == 2);   // stereo again
}

//==============================================================================
namespace
{
    /** A computer with speakers and headphones, a built-in microphone and a USB one, and Aether
        running on it. */
    struct Desk
    {
        explicit Desk (const juce::StringArray& unpluggedAtFirst = {})
        {
            auto ownedType = std::make_unique<FakeDeviceType> (juce::StringArray { "Built-in Mic", "USB Mic" });
            type = ownedType.get();
            type->getSockets().outputs = { "Speakers", "Headphones" };

            if (! unpluggedAtFirst.isEmpty())
                type->unplug (unpluggedAtFirst);

            AudioDeviceService::DeviceTypeList types;
            types.push_back (std::move (ownedType));
            service = std::make_unique<AudioDeviceService> (settings(), std::move (types));
            runImmediately (*service);
            settle();
        }

        /** Shared by every Desk of a test: what Aether remembers when it's closed and opened again. */
        static juce::PropertySet& settings()
        {
            static juce::PropertySet remembered;
            return remembered;
        }

        void choose (const juce::String& output, const juce::String& input)
        {
            auto setup = service->getDeviceManager().getAudioDeviceSetup();
            setup.outputDeviceName = output;
            setup.inputDeviceName = input;
            setup.useDefaultInputChannels = true;
            REQUIRE (service->applySetup (setup).isEmpty());
            settle();
        }

        /** Delivers the messages that something changed, as the app's message loop does. */
        void settle()
        {
            for (int i = 0; i < 20; ++i)
                service->getDeviceManager().dispatchPendingMessages();
        }

        void unplug (const juce::StringArray& names)
        {
            type->unplug (names);
            settle();
        }

        void plugIn (const juce::StringArray& outputs, const juce::StringArray& inputs)
        {
            type->plugIn (outputs, inputs);
            settle();
        }

        /** A second goes by. */
        void waitASecond()
        {
            juce::Thread::sleep (AudioDeviceService::reconnectMilliseconds + 50);
            juce::Timer::callPendingTimersSynchronously();
            settle();
        }

        /** What's open and really works, e.g. "Headphones, USB Mic". */
        juce::String inUse() const
        {
            auto* device = dynamic_cast<FakeDevice*> (service->getDeviceManager().getCurrentAudioDevice());
            juce::StringArray working;

            if (device != nullptr && device->outputWorks())
                working.add (device->getName());
            if (device != nullptr && device->inputWorks())
                working.add (device->getInputName());

            return working.joinIntoString (", ");
        }

        juce::String remembered() const
        {
            const auto xml = settings().getXmlValue (AudioDeviceService::settingsKey);
            return xml == nullptr ? juce::String()
                                  : xml->getStringAttribute ("audioOutputDeviceName") + ", " + xml->getStringAttribute ("audioInputDeviceName");
        }

        juce::ScopedJuceInitialiser_GUI juce;
        FakeDeviceType* type = nullptr;
        std::unique_ptr<AudioDeviceService> service;
    };
}

TEST_CASE ("A microphone that's unplugged and plugged in again works again", "[devices][unplugged]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Speakers", "USB Mic");
    REQUIRE (desk.inUse() == "Speakers, USB Mic");

    // Unplugged: the sound goes on, without a microphone (not with another one, that nobody chose).
    desk.unplug ({ "USB Mic" });
    CHECK (desk.inUse() == "Speakers");
    CHECK (desk.service->getNumInputChannels() == 0);
    CHECK (desk.service->getProblemMessage().contains ("\"USB Mic\" isn't plugged in"));
    CHECK (desk.service->getProblemMessage().contains ("only MIDI can be recorded"));
    CHECK (desk.remembered() == "Speakers, USB Mic");

    // The message can be closed, and stays closed.
    desk.service->dismissProblemMessage();
    desk.service->handleDeviceChange();
    CHECK (desk.service->getProblemMessage().isEmpty());

    desk.plugIn ({}, { "USB Mic" });
    CHECK (desk.inUse() == "Speakers, USB Mic");
    CHECK (desk.service->getNumInputChannels() == 2);
    CHECK (desk.service->getProblemMessage().isEmpty());
    CHECK (desk.remembered() == "Speakers, USB Mic");

    // Nothing more happens by itself.
    const auto opened = desk.type->getSockets().timesOpened;
    desk.waitASecond();
    CHECK (desk.type->getSockets().timesOpened == opened);

    // The next time, it's explained again. And it keeps working, however often it's done.
    for (int i = 0; i < 8; ++i)
    {
        desk.unplug ({ "USB Mic" });
        CHECK (desk.inUse() == "Speakers");
        CHECK (desk.service->getProblemMessage().contains ("USB Mic"));
        desk.plugIn ({}, { "USB Mic" });
        CHECK (desk.inUse() == "Speakers, USB Mic");
    }
}

TEST_CASE ("Headphones that are unplugged are gone back to, and stay chosen", "[devices][unplugged]")
{
    Desk::settings().clear();

    {
        Desk desk;
        desk.choose ("Headphones", "USB Mic");
        int released = 0;
        desk.service->onMidiInputLost = [&released] { ++released; };

        desk.unplug ({ "Headphones" });
        CHECK (desk.inUse() == "Speakers, USB Mic");
        CHECK (desk.service->getProblemMessage().contains ("you hear Aether through \"Speakers\""));
        CHECK_FALSE (desk.service->getProblemMessage().contains ("only MIDI"));
        CHECK (released == 1);

        // The buffer size is changed meanwhile: it's for the headphones too.
        auto setup = desk.service->getDeviceManager().getAudioDeviceSetup();
        setup.bufferSize = 128;
        REQUIRE (desk.service->applySetup (setup).isEmpty());
        desk.settle();
        CHECK (desk.inUse() == "Speakers, USB Mic");

        desk.plugIn ({ "Headphones" }, {});
        CHECK (desk.inUse() == "Headphones, USB Mic");
        CHECK (desk.service->getDeviceManager().getCurrentAudioDevice()->getCurrentBufferSizeSamples() == 128);
        CHECK (desk.service->getProblemMessage().isEmpty());

        // Everything goes (a USB interface with both), and Aether is closed without it.
        desk.unplug ({ "Headphones", "USB Mic" });
        CHECK (desk.inUse() == "Speakers");
        CHECK (desk.service->getProblemMessage().contains ("\"Headphones\" and \"USB Mic\" aren't plugged in"));
    }

    // It's still what's used next time, whether it's there at once...
    {
        Desk desk;
        CHECK (desk.inUse() == "Headphones, USB Mic");
        CHECK (desk.service->getProblemMessage().isEmpty());
    }

    // ...or only plugged in (or switched on) after Aether has started.
    Desk desk ({ "Headphones", "USB Mic" });
    CHECK (desk.inUse() == "Speakers");
    CHECK (desk.remembered() == "Headphones, USB Mic");
    desk.plugIn ({}, { "USB Mic" });
    CHECK (desk.inUse() == "Speakers, USB Mic");
    desk.plugIn ({ "Headphones" }, {});
    CHECK (desk.inUse() == "Headphones, USB Mic");
}

TEST_CASE ("Choosing another device while one is unplugged is respected", "[devices][unplugged]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Headphones", "USB Mic");
    desk.unplug ({ "USB Mic" });
    CHECK (desk.inUse() == "Headphones");

    desk.choose ("Headphones", "Built-in Mic");
    CHECK (desk.inUse() == "Headphones, Built-in Mic");
    CHECK (desk.service->getProblemMessage().isEmpty());
    CHECK (desk.remembered() == "Headphones, Built-in Mic");

    desk.plugIn ({}, { "USB Mic" });
    CHECK (desk.inUse() == "Headphones, Built-in Mic");
}

TEST_CASE ("A device that's plugged in again doesn't interrupt a recording", "[devices][unplugged][recording]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Headphones", {});
    desk.unplug ({ "Headphones" });
    REQUIRE (desk.inUse() == "Speakers");

    bool recording = true;
    desk.service->isRecording = [&recording] { return recording; };
    desk.plugIn ({ "Headphones" }, {});
    CHECK (desk.inUse() == "Speakers");
    desk.waitASecond();
    CHECK (desk.inUse() == "Speakers");

    recording = false;
    desk.waitASecond();
    CHECK (desk.inUse() == "Headphones");
}

namespace
{
    using namespace aether;

    /** The engine, a project and the recorder, connected to the desk's sound card as in the app. */
    struct Studio
    {
        explicit Studio (Desk& d) : desk (d)
        {
            folder.createDirectory();
            vocals = edit::addTrack (project, TrackKind::audio, -1, true, "Vocals").getId();
            edit::setArmed (project, { vocals }, true);
            desk.service->addAudioCallback (&engine);
            desk.service->isRecording = [this] { return engine.getRecordingStatus().recording; };
            recorder.onFinished = [this] (const juce::StringArray& ids) { clipIds = ids; };
            recorder.onProblem = [this] (const juce::String& problem) { problems.add (problem); };
            recorder.restartSoundCard = [this] { desk.service->restartDevice(); };
        }

        ~Studio()
        {
            desk.service->removeAudioCallback (&engine);
            desk.service->isRecording = {};
            folder.deleteRecursively();
        }

        void play (double seconds)
        {
            for (int left = (int) (seconds * 100.0); left > 0; --left)   // (blocks of 480 samples)
            {
                sync.flush();
                if (auto* device = dynamic_cast<FakeDevice*> (desk.service->getDeviceManager().getCurrentAudioDevice()))
                    device->runBlock (0.5f);
                engine.collectGarbage();
            }
        }

        /** What an audio clip's file holds, `seconds` after its start. */
        float levelAt (const juce::String& clipId, double seconds) const
        {
            juce::WavAudioFormat wav;
            const auto file = resolveClipFile (location, clips::findClip (project, clipId).getFile());
            std::unique_ptr<juce::AudioFormatReader> reader (wav.createReaderFor (new juce::FileInputStream (file), true));
            REQUIRE (reader != nullptr);
            juce::AudioBuffer<float> sample (2, 1);
            reader->read (&sample, 0, 1, (juce::int64) (seconds * 48000.0), true, true);
            return sample.getSample (0, 0);
        }

        Desk& desk;
        juce::File folder = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                .getChildFile ("aether-unplug-test-" + juce::Uuid().toString());
        ProjectLocation location { folder.getChildFile ("Song.aether") };
        Project project;
        juce::String vocals;
        AudioEngine engine;
        AudioFileCache cache;
        TimelineSync sync { project, engine, cache, [this] { return location; } };
        Recorder recorder { project, engine, sync, [this] { return location; }, [] { return 0; },
                            [this] { return desk.service->getNumInputChannels(); } };
        juce::StringArray clipIds, problems;
    };
}

TEST_CASE ("A microphone pulled out while recording: the take is kept, and plugged in again it records again", "[devices][unplugged][recording]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Speakers", "USB Mic");
    Studio studio (desk);
    auto& recorder = studio.recorder;

    studio.play (0.1);
    REQUIRE (recorder.start().isEmpty());
    studio.play (2.0);
    REQUIRE (studio.engine.getRecordingStatus().recording);

    // Out: it takes Windows a moment to say so (half a second of silence).
    ++desk.type->getSockets().timesUnplugged["USB Mic"];
    studio.play (0.5);
    desk.unplug ({ "USB Mic" });
    studio.play (0.1);
    recorder.poll();

    CHECK_FALSE (recorder.isActive());
    REQUIRE (studio.clipIds.size() == 1);
    REQUIRE (studio.problems.size() == 1);
    CHECK (studio.problems[0].contains ("What was recorded until then is kept"));
    const auto clip = clips::findClip (studio.project, studio.clipIds[0]);
    CHECK (std::abs ((double) clip.getDuration() / 48000.0 - 2.5) < 0.02);
    CHECK (studio.levelAt (studio.clipIds[0], 1.9) > 0.49f);

    // Without a microphone, recording says so. The rest goes on.
    CHECK (recorder.start().contains ("No microphone"));
    studio.engine.play();
    studio.play (0.1);
    CHECK (studio.engine.getTransportStatus().playing);

    // In again: the next take has sound.
    desk.plugIn ({}, { "USB Mic" });
    studio.engine.stop();
    studio.play (0.1);
    studio.problems.clear();
    REQUIRE (recorder.start().isEmpty());
    studio.play (1.0);
    recorder.stop();
    studio.play (0.02);
    recorder.poll();
    CHECK (studio.problems.isEmpty());
    REQUIRE (studio.clipIds.size() == 1);
    CHECK (studio.levelAt (studio.clipIds[0], 0.5) > 0.49f);
}

TEST_CASE ("A sound card that hangs while recording is restarted, and the take is kept", "[devices][recording]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Speakers", "USB Mic");
    Studio studio (desk);
    auto& recorder = studio.recorder;

    // Singing and playing at the same time.
    const auto keys = edit::addTrack (studio.project, TrackKind::midi, -1, true, "Keys").getId();
    edit::setArmed (studio.project, { studio.vocals, keys }, true);
    studio.play (0.1);
    REQUIRE (recorder.start().isEmpty());
    studio.play (1.0);
    studio.engine.handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOn (1, 60, (juce::uint8) 100));
    studio.play (0.5);
    studio.engine.handleIncomingMidiMessage (nullptr, juce::MidiMessage::noteOff (1, 60));
    studio.play (0.5);

    // It hangs: no more blocks, and nobody says that it stopped.
    const auto opened = desk.type->getSockets().timesOpened;

    SECTION ("when the song is closed")
    {
        CHECK (recorder.finishNow (50));
    }

    SECTION ("when Stop is pressed")
    {
        recorder.hangsAfterMs = 100;
        recorder.poll();
        CHECK (desk.type->getSockets().timesOpened == opened);   // (it may only be slow, as long as nobody stops it)
        recorder.stop();
        recorder.poll();
        CHECK (recorder.isActive());
        juce::Thread::sleep (120);
        recorder.poll();
        recorder.poll();
    }

    CHECK (desk.type->getSockets().timesOpened == opened + 1);
    CHECK_FALSE (recorder.isActive());
    REQUIRE (studio.clipIds.size() == 2);
    REQUIRE (studio.problems.size() == 1);
    CHECK (studio.problems[0].contains ("What was recorded until then is kept"));

    for (const auto& id : studio.clipIds)
    {
        const auto clip = clips::findClip (studio.project, id);

        if (clip.isMidi())
            CHECK (midi::audibleNotes (clip).size() == 1);
        else
            CHECK (studio.levelAt (id, 1.9) > 0.49f);
    }

    // And it works again.
    desk.settle();
    CHECK (desk.inUse() == "Speakers, USB Mic");
    studio.engine.play();
    studio.play (0.1);
    CHECK (studio.engine.getTransportStatus().playing);
}

TEST_CASE ("A device that isn't ready at once is tried again, but not for ever", "[devices][unplugged]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Headphones", {});
    desk.unplug ({ "Headphones" });

    desk.type->getSockets().notReady = { "Headphones" };
    desk.plugIn ({ "Headphones" }, {});
    CHECK (desk.inUse() == "Speakers");   // the sound goes on meanwhile

    SECTION ("ready a moment later")
    {
        desk.type->getSockets().notReady.clear();
        desk.waitASecond();
        CHECK (desk.inUse() == "Headphones");
        CHECK (desk.service->getProblemMessage().isEmpty());
    }

    SECTION ("another program is using it")
    {
        const auto before = desk.type->getSockets().timesOpened;

        for (int i = 0; i < AudioDeviceService::maxFailedAttempts; ++i)
            desk.waitASecond();

        const auto opened = desk.type->getSockets().timesOpened;
        CHECK (opened - before <= 2 * AudioDeviceService::maxFailedAttempts);
        CHECK (desk.inUse() == "Speakers");
        CHECK (desk.service->getProblemMessage().contains ("(Headphones) is there, but Aether can't open it"));
        CHECK (desk.remembered() == "Headphones, ");

        desk.waitASecond();
        CHECK (desk.type->getSockets().timesOpened == opened);

        // The program is closed, and the headphones are plugged in again.
        desk.type->getSockets().notReady.clear();
        desk.unplug ({ "Headphones" });
        CHECK (desk.service->getProblemMessage().contains ("isn't plugged in"));
        desk.plugIn ({ "Headphones" }, {});
        CHECK (desk.inUse() == "Headphones");
        CHECK (desk.service->getProblemMessage().isEmpty());
    }
}

TEST_CASE ("A device that closes by itself is opened again", "[devices][unplugged]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Speakers", "USB Mic");

    // Windows ends the connection (e.g. a loose plug), though nothing seems to be missing.
    ++desk.type->getSockets().timesUnplugged["USB Mic"];
    desk.service->getDeviceManager().getCurrentAudioDevice()->close();
    CHECK (desk.inUse().isEmpty());
    desk.settle();
    CHECK (desk.inUse() == "Speakers, USB Mic");

    // One that closes again and again is given up on.
    for (int i = 0; i < 3 * AudioDeviceService::maxReopensInARow; ++i)
    {
        desk.service->getDeviceManager().getCurrentAudioDevice()->close();
        desk.settle();
    }
    CHECK (desk.type->getSockets().timesOpened < 2 * AudioDeviceService::maxReopensInARow);
    CHECK (desk.inUse().isEmpty());
}

TEST_CASE ("Without any sound device, Aether waits for one", "[devices][unplugged]")
{
    Desk::settings().clear();
    Desk desk;
    desk.choose ("Speakers", "USB Mic");

    // The only sound card goes, and comes back.
    desk.unplug ({ "Speakers", "Headphones", "USB Mic", "Built-in Mic" });
    CHECK (desk.inUse().isEmpty());
    CHECK (desk.service->getProblemMessage().contains ("there's no sound, and only MIDI can be recorded"));
    CHECK (desk.remembered() == "Speakers, USB Mic");
    desk.waitASecond();
    desk.plugIn ({ "Speakers" }, { "USB Mic" });
    CHECK (desk.inUse() == "Speakers, USB Mic");
    CHECK (desk.service->getProblemMessage().isEmpty());
}

TEST_CASE ("A MIDI keyboard that's turned off and on again works again", "[devices][midi]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    const juce::MidiDeviceInfo piano { "MIDI device", "usb#vid_0f54&pid_0101#1" }, pads { "Pads", "usb#pads" };
    FakeKeyboards keyboards;
    keyboards.plugIn (piano);

    AudioDeviceService service (settings, fakeTypes());
    int lost = 0;
    service.onMidiInputLost = [&lost] { ++lost; };
    service.setMidiPorts (keyboards.ports());
    CHECK (keyboards.works (piano));
    CHECK (service.getEnabledMidiInputNames() == juce::StringArray { "Kawai keyboard (MIDI device)" });

    // Another keyboard comes and goes: this one isn't disturbed. (The service refreshes by itself
    // when the computer says that something was plugged in or out.)
    keyboards.plugIn (pads);
    service.refreshMidiInputs();
    CHECK (keyboards.works (pads));
    CHECK (keyboards.works (piano));
    CHECK (lost == 0);

    keyboards.unplug (pads);
    service.refreshMidiInputs();
    CHECK (keyboards.works (piano));
    CHECK (lost == 1);

    // Turned off: what was held on it has to be let go.
    keyboards.unplug (piano);
    service.refreshMidiInputs();
    CHECK (service.getMidiInputs().empty());
    CHECK (lost == 2);
    service.refreshMidiInputs();
    CHECK (lost == 2);

    // And on again.
    keyboards.plugIn (piano);
    service.refreshMidiInputs();
    CHECK (keyboards.works (piano));
    CHECK (lost == 2);
}

TEST_CASE ("A MIDI keyboard that another program is using isn't taken for one you switched off", "[devices][midi]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    const juce::MidiDeviceInfo piano { "Piano", "usb#piano" };
    FakeKeyboards keyboards;
    keyboards.plugIn (piano);
    keyboards.inUseElsewhere.add (piano.identifier);

    {
        AudioDeviceService service (settings, fakeTypes());
        service.setMidiPorts (keyboards.ports());
        service.getDeviceManager().dispatchPendingMessages();   // (a change of device used to remember it as off)

        const auto inputs = service.getMidiInputs();
        REQUIRE (inputs.size() == 1);
        CHECK (inputs[0].name == "Piano");
        CHECK_FALSE (inputs[0].on);
        CHECK_FALSE (inputs[0].switchedOff);

        // The other program is closed: trying again is enough.
        keyboards.inUseElsewhere.clear();
        service.refreshMidiInputs();
        CHECK (keyboards.works (piano));
        keyboards.connections.clear();
    }

    AudioDeviceService service (settings, fakeTypes());   // the next time Aether starts
    service.setMidiPorts (keyboards.ports());
    CHECK (keyboards.works (piano));
}

TEST_CASE ("A MIDI keyboard that isn't ready at once is tried again", "[devices][midi]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    const juce::MidiDeviceInfo piano { "Piano", "usb#piano" };
    FakeKeyboards keyboards;
    AudioDeviceService service (settings, fakeTypes());
    service.setMidiPorts (keyboards.ports());

    keyboards.plugIn (piano);
    keyboards.inUseElsewhere.add (piano.identifier);   // (Windows is still setting it up)
    service.refreshMidiInputs();
    CHECK_FALSE (keyboards.works (piano));
    keyboards.inUseElsewhere.clear();

    juce::Thread::sleep (AudioDeviceService::midiRetryMilliseconds + 50);
    juce::Timer::callPendingTimersSynchronously();
    CHECK (keyboards.works (piano));
}

TEST_CASE ("Aether remembers which MIDI keyboards you switched off", "[devices][midi]")
{
    juce::ScopedJuceInitialiser_GUI juce;
    juce::PropertySet settings;
    const juce::MidiDeviceInfo piano { "Piano", "usb#piano" }, pads { "Pads", "usb#pads" };
    FakeKeyboards keyboards;
    keyboards.plugIn (piano);
    keyboards.plugIn (pads);

    {
        AudioDeviceService service (settings, fakeTypes());
        service.setMidiPorts (keyboards.ports());
        int lost = 0;
        service.onMidiInputLost = [&lost] { ++lost; };

        service.switchMidiInput (pads.identifier, false);
        CHECK_FALSE (keyboards.works (pads));
        CHECK (keyboards.works (piano));
        CHECK (lost == 1);
        CHECK (service.getEnabledMidiInputNames() == juce::StringArray { "Piano" });

        // JUCE's device manager opens the ones it knows by itself when something is plugged in.
        keyboards.connections[pads.identifier] = true;
        service.refreshMidiInputs();
        CHECK_FALSE (keyboards.works (pads));
        keyboards.connections.clear();
    }

    AudioDeviceService service (settings, fakeTypes());
    service.setMidiPorts (keyboards.ports());
    CHECK (keyboards.works (piano));
    CHECK_FALSE (keyboards.works (pads));
    CHECK (service.getMidiInputs()[1].switchedOff);

    service.switchMidiInput (pads.identifier, true);
    CHECK (keyboards.works (pads));
    CHECK_FALSE (service.getMidiInputs()[1].switchedOff);
}
