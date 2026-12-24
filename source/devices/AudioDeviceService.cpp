// Aether - Copyright (C) 2026 The Aether authors. Licensed under the GNU AGPLv3 or later.
#include "AudioDeviceService.h"

#include "DriverErrors.h"
#include "MidiKeyboards.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace aether
{

AudioDeviceService::AudioDeviceService (juce::PropertySet& settingsToUse, DeviceTypeList customDeviceTypes)
    : settings (settingsToUse),
      runDeferred ([] (std::function<void()> work) { juce::MessageManager::callAsync (std::move (work)); })
{
    // When custom types are added first, JUCE doesn't add the real drivers.
    for (auto& type : customDeviceTypes)
        deviceManager.addAudioDeviceType (std::move (type));

    // Up to 2 inputs (e.g. a microphone) and 2 outputs (left/right speakers).
    constexpr int numInputChannels = 2;
    constexpr int numOutputChannels = 2;
    constexpr bool selectDefaultDeviceOnFailure = true;

    auto savedState = settings.getXmlValue (settingsKey);
    startupError = deviceManager.initialise (numInputChannels, numOutputChannels,
                                             savedState.get(), selectDefaultDeviceOnFailure);

    if (deviceManager.getCurrentAudioDevice() != nullptr)
        lastWorking = WorkingConfig { deviceManager.getCurrentAudioDeviceType(), deviceManager.getAudioDeviceSetup() };

    // Something chosen last time isn't plugged in (yet): it stays chosen (see followPluggedInDevices).
    if (savedState != nullptr)
        if (const auto saved = fromXml (*savedState); ! isPluggedIn (saved.typeName, saved.setup.outputDeviceName, false)
                                                      || ! isPluggedIn (saved.typeName, saved.setup.inputDeviceName, true))
            unplugged = saved;

    // MIDI: everything on, now and whenever something is plugged in.
    setMidiPorts ({ [] { return juce::MidiInput::getAvailableDevices(); },
                    [this] (const juce::String& identifier) { return deviceManager.isMidiInputDeviceEnabled (identifier); },
                    [this] (const juce::String& identifier, bool open) { deviceManager.setMidiInputDeviceEnabled (identifier, open); } });
    midiDevicesChanged = juce::MidiDeviceListConnection::make ([this] { refreshMidiInputs(); });

    deviceManager.addChangeListener (this);

    if (unplugged.has_value())
        handleDeviceChange();   // use the part of it that is there
}

AudioDeviceService::~AudioDeviceService()
{
    deviceManager.removeChangeListener (this);
    saveState();
    deviceManager.closeAudioDevice();
}

void AudioDeviceService::setDeferredRunner (std::function<void (std::function<void()>)> runner)
{
    runDeferred = std::move (runner);
}

void AudioDeviceService::addAudioCallback (juce::AudioIODeviceCallback* callback)
{
    deviceManager.addAudioCallback (callback);
}

void AudioDeviceService::removeAudioCallback (juce::AudioIODeviceCallback* callback)
{
    deviceManager.removeAudioCallback (callback);
}

void AudioDeviceService::addMidiCallback (juce::MidiInputCallback* callback)
{
    deviceManager.addMidiInputDeviceCallback ({}, callback);   // {} = from every enabled input
}

void AudioDeviceService::removeMidiCallback (juce::MidiInputCallback* callback)
{
    deviceManager.removeMidiInputDeviceCallback ({}, callback);
}

void AudioDeviceService::setMidiPorts (MidiPorts ports)
{
    midi = std::move (ports);
    openMidiInputs.clear();
    refreshMidiInputs();
}

juce::StringArray AudioDeviceService::getSwitchedOffMidiInputs() const
{
    auto names = juce::StringArray::fromLines (settings.getValue (midiOffKey));
    names.removeEmptyStrings();
    return names;
}

void AudioDeviceService::refreshMidiInputs()
{
    constexpr int numRetries = 5;
    midiRetriesLeft = connectMidiInputs() ? 0 : numRetries;

    if (midiRetriesLeft > 0)
        midiRetry.startTimer (midiRetryMilliseconds);
    else
        midiRetry.stopTimer();
}

void AudioDeviceService::retryMidiInputs()
{
    if (connectMidiInputs() || --midiRetriesLeft <= 0)
        midiRetry.stopTimer();
}

bool AudioDeviceService::connectMidiInputs()
{
    const auto available = midi.available();
    const auto switchedOff = getSwitchedOffMidiInputs();
    const auto before = std::exchange (openMidiInputs, {});
    bool allOpened = true;

    // Gone (unplugged, or the keyboard was turned off). JUCE keeps the dead connection as if it
    // were open, and then wouldn't open the input again when it comes back.
    for (const auto& identifier : before)
        if (std::none_of (available.begin(), available.end(), [&] (const auto& d) { return d.identifier == identifier; }))
        {
            midi.setOpen (identifier, false);
            juce::Logger::writeToLog ("MIDI input gone: " + identifier);
        }

    for (const auto& device : available)
    {
        const auto wanted = ! switchedOff.contains (device.name);
        const auto wasOpen = midi.isOpen (device.identifier);

        if (wasOpen != wanted)
            midi.setOpen (device.identifier, wanted);

        const auto isOpen = midi.isOpen (device.identifier);

        if (isOpen)
            openMidiInputs.add (device.identifier);
        else if (wanted)
            allOpened = false;

        if (isOpen != wasOpen || isOpen != wanted)
            juce::Logger::writeToLog (juce::String (isOpen ? "MIDI input switched on: "
                                                           : wanted ? "MIDI input couldn't be opened (is another program using it?): "
                                                                    : "MIDI input switched off: ")
                                      + midikeyboards::displayName (device.name, device.identifier)
                                      + " (Windows calls it \"" + device.name + "\", at " + device.identifier + ")");
    }

    const auto lost = std::any_of (before.begin(), before.end(), [this] (const auto& id) { return ! openMidiInputs.contains (id); });

    if (lost && onMidiInputLost)
        onMidiInputLost();

    return allOpened;
}

std::vector<AudioDeviceService::MidiInputInfo> AudioDeviceService::getMidiInputs() const
{
    const auto switchedOff = getSwitchedOffMidiInputs();
    std::vector<MidiInputInfo> inputs;

    for (const auto& device : midi.available())
        inputs.push_back ({ device.identifier, midikeyboards::displayName (device.name, device.identifier),
                            midi.isOpen (device.identifier), switchedOff.contains (device.name) });

    return inputs;
}

void AudioDeviceService::switchMidiInput (const juce::String& identifier, bool on)
{
    auto switchedOff = getSwitchedOffMidiInputs();

    for (const auto& device : midi.available())
        if (device.identifier == identifier)
        {
            if (on)
                switchedOff.removeString (device.name);
            else
                switchedOff.addIfNotAlreadyThere (device.name);
        }

    settings.setValue (midiOffKey, switchedOff.joinIntoString ("\n"));
    refreshMidiInputs();
}

juce::StringArray AudioDeviceService::getEnabledMidiInputNames() const
{
    juce::StringArray names;

    for (const auto& input : getMidiInputs())
        if (input.on)
            names.add (input.name);

    return names;
}

int AudioDeviceService::getKeyboardTouch() const
{
    return (int) midikeyboards::touchFromInt (settings.getIntValue (midikeyboards::touchSettingKey,
                                                                    (int) midikeyboards::Touch::normal));
}

void AudioDeviceService::setKeyboardTouch (int touch)
{
    settings.setValue (midikeyboards::touchSettingKey, (int) midikeyboards::touchFromInt (touch));
}

LatencyInfo AudioDeviceService::getLatencyInfo() const
{
    LatencyInfo info;

    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        info.sampleRate = device->getCurrentSampleRate();
        info.bufferSizeSamples = device->getCurrentBufferSizeSamples();
        info.hasInput = ! device->getActiveInputChannels().isZero();
        info.hasOutput = ! device->getActiveOutputChannels().isZero();
        info.inputLatencySamples = info.hasInput ? device->getInputLatencyInSamples() : 0;
        info.outputLatencySamples = info.hasOutput ? device->getOutputLatencyInSamples() : 0;

        const auto key = measuredLatencyKey();
        if (key.isNotEmpty() && settings.containsKey (key))
            info.measuredRoundTripSamples = settings.getIntValue (key, -1);
    }

    return info;
}

juce::String AudioDeviceService::measuredLatencyKey() const
{
    auto* device = deviceManager.getCurrentAudioDevice();

    if (device == nullptr)
        return {};

    // A measurement only applies to exactly the setting it was made with.
    const auto setup = deviceManager.getAudioDeviceSetup();
    return "measuredLatency|" + deviceManager.getCurrentAudioDeviceType() + "|" + setup.inputDeviceName + "|"
         + setup.outputDeviceName + "|" + juce::String (device->getCurrentSampleRate()) + "|"
         + juce::String (device->getCurrentBufferSizeSamples());
}

void AudioDeviceService::setMeasuredRoundTrip (int samples)
{
    const auto key = measuredLatencyKey();

    if (key.isEmpty())
        return;

    if (samples < 0)
        settings.removeValue (key);
    else
        settings.setValue (key, samples);
}

int AudioDeviceService::getNumInputChannels() const
{
    if (auto* device = deviceManager.getCurrentAudioDevice())
        return device->getActiveInputChannels().countNumberOfSetBits();

    return 0;
}

juce::String AudioDeviceService::describeCurrentDevice() const
{
    auto* device = deviceManager.getCurrentAudioDevice();

    if (device == nullptr)
        return {};

    const auto rateKHz = device->getCurrentSampleRate() / 1000.0;
    const auto rateText = juce::String (rateKHz, rateKHz == std::floor (rateKHz) ? 0 : 1) + " kHz";

    const auto separator = juce::String::fromUTF8 (" \xc2\xb7 ");   // " · "
    return device->getTypeName() + separator + device->getName() + separator + rateText;
}

void AudioDeviceService::saveState()
{
    // While something is unplugged, what was chosen stays remembered, not what's used meanwhile.
    if (auto state = unplugged.has_value() ? toXml (*unplugged) : deviceManager.createStateXml())
        settings.setValue (settingsKey, state.get());
}

std::unique_ptr<juce::XmlElement> AudioDeviceService::toXml (const WorkingConfig& config)
{
    // As JUCE writes it (AudioDeviceManager::createStateXml), which reads it at start-up.
    auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
    xml->setAttribute ("deviceType", config.typeName);
    xml->setAttribute ("audioOutputDeviceName", config.setup.outputDeviceName);
    xml->setAttribute ("audioInputDeviceName", config.setup.inputDeviceName);
    xml->setAttribute ("audioDeviceRate", config.setup.sampleRate);
    xml->setAttribute ("audioDeviceBufferSize", config.setup.bufferSize);

    if (! config.setup.useDefaultInputChannels)
        xml->setAttribute ("audioDeviceInChans", config.setup.inputChannels.toString (2));

    if (! config.setup.useDefaultOutputChannels)
        xml->setAttribute ("audioDeviceOutChans", config.setup.outputChannels.toString (2));

    return xml;
}

AudioDeviceService::WorkingConfig AudioDeviceService::fromXml (const juce::XmlElement& xml)
{
    WorkingConfig config;
    config.typeName = xml.getStringAttribute ("deviceType");
    config.setup.outputDeviceName = xml.getStringAttribute ("audioOutputDeviceName");
    config.setup.inputDeviceName = xml.getStringAttribute ("audioInputDeviceName");
    config.setup.sampleRate = xml.getDoubleAttribute ("audioDeviceRate");
    config.setup.bufferSize = xml.getIntAttribute ("audioDeviceBufferSize");
    config.setup.useDefaultInputChannels = ! xml.hasAttribute ("audioDeviceInChans");
    config.setup.useDefaultOutputChannels = ! xml.hasAttribute ("audioDeviceOutChans");
    config.setup.inputChannels.parseString (xml.getStringAttribute ("audioDeviceInChans", "11"), 2);
    config.setup.outputChannels.parseString (xml.getStringAttribute ("audioDeviceOutChans", "11"), 2);
    return config;
}

void AudioDeviceService::changeListenerCallback (juce::ChangeBroadcaster*)
{
    handleDeviceChange();
}

void AudioDeviceService::restartDevice()
{
    if (deviceManager.getCurrentAudioDevice() == nullptr)
        return;

    deviceManager.closeAudioDevice();
    deviceManager.restartLastAudioDevice();
}

bool AudioDeviceService::isPluggedIn (const juce::String& typeName, const juce::String& deviceName, bool isInput) const
{
    if (deviceName.isEmpty())
        return true;   // none was chosen, so nothing is missing

    if (auto* type = deviceManager.getCurrentDeviceTypeObject(); type != nullptr && type->getTypeName() == typeName)
        return type->getDeviceNames (isInput).contains (deviceName);

    return false;
}

/** Microphones, headphones and sound cards come and go: unplugged, switched off, or not there yet
    when Aether starts. JUCE only does something about it when it's the speakers that go (it opens the
    default devices instead). A microphone that goes stays dead, also after it's plugged in again,
    and nothing that was chosen is ever gone back to.

    So here: what should be open is what was chosen, or as much of it as is plugged in. If the
    speakers are gone, others are used meanwhile. If the microphone is gone, there is none: another
    one, that nobody chose, might howl through the speakers.

    Returns true if there's nothing more to do now: something else was opened (which calls
    handleDeviceChange() again), or there's nothing to open yet. */
bool AudioDeviceService::followPluggedInDevices()
{
    const auto chosen = unplugged.has_value() ? unplugged : lastWorking;
    auto* type = deviceManager.getCurrentDeviceTypeObject();

    if (! chosen.has_value() || type == nullptr || type->getTypeName() != chosen->typeName)
        return false;

    const auto hasOutput = isPluggedIn (chosen->typeName, chosen->setup.outputDeviceName, false);
    const auto hasInput = isPluggedIn (chosen->typeName, chosen->setup.inputDeviceName, true);
    const auto hasAll = hasOutput && hasInput;
    const auto current = deviceManager.getAudioDeviceSetup();
    auto* device = deviceManager.getCurrentAudioDevice();

    // A device can also close by itself: Windows ends its connection when it's unplugged, even if
    // it's plugged in again too quickly for that to be noticed.
    const auto closed = device != nullptr && ! device->isOpen()
                        && ! (current.inputChannels.isZero() && current.outputChannels.isZero());

    if (hasAll && ! unplugged.has_value() && ! closed && ! reopening)
        return false;   // nothing is missing (if something else is open now, the user has just chosen it)

    auto wanted = chosen->setup;

    if (! hasOutput)
    {
        const auto outputs = type->getDeviceNames (false);
        wanted.outputDeviceName = outputs.contains (current.outputDeviceName) ? current.outputDeviceName
                                                                              : outputs[std::max (0, type->getDefaultDeviceIndex (false))];
    }

    if (! hasInput)
    {
        wanted.inputDeviceName = {};
        wanted.inputChannels.clear();
        wanted.useDefaultInputChannels = true;
    }

    if (! hasAll)
    {
        const auto news = ! unplugged.has_value();
        unplugged = chosen;
        explainWhatIsUnplugged (hasOutput, hasInput, wanted.outputDeviceName);

        if (news)
            saveState();

        // When the speakers go, JUCE also closes every MIDI input and opens them again.
        if (news && ! hasOutput)
        {
            if (onMidiInputLost)
                onMidiInputLost();

            refreshMidiInputs();
        }
    }

    if (device != nullptr && ! closed && current.outputDeviceName == wanted.outputDeviceName
        && current.inputDeviceName == wanted.inputDeviceName)
    {
        // As it should be, for now or altogether.
        reconnect.stopTimer();
        reopening = false;
        failedAttempts = 0;

        if (hasAll)
            forgetUnplugged();

        return false;
    }

    if (wanted.outputDeviceName.isEmpty() && wanted.inputDeviceName.isEmpty())
    {
        // Nothing to open: wait until something is plugged in. (JUCE may have opened a microphone.)
        reconnect.stopTimer();

        if (device != nullptr)
            deviceManager.closeAudioDevice();

        return true;
    }

    // After an attempt that failed (which also calls this), wait for the timer before the next; and
    // after a few of them, for something to change.
    const auto attempt = wanted.outputDeviceName + "|" + wanted.inputDeviceName;
    const auto now = juce::Time::getMillisecondCounter();

    if (attempt != lastAttempt)
        failedAttempts = 0;

    if (failedAttempts >= maxFailedAttempts)
        return false;

    if (failedAttempts > 0 && reconnect.isTimerRunning() && now - lastReopenTime < (juce::uint32) reconnectMilliseconds / 2)
        return device == nullptr;

    // Something came back, but what's open meanwhile works too: not in the middle of a recording.
    const auto currentWorks = device != nullptr && ! closed && isPluggedIn (chosen->typeName, current.outputDeviceName, false)
                              && isPluggedIn (chosen->typeName, current.inputDeviceName, true);

    if (currentWorks && isRecording && isRecording())
    {
        reconnect.startTimer (reconnectMilliseconds);
        return false;
    }

    // Don't go on for ever if it keeps closing by itself, or coming and going.
    reconnect.stopTimer();
    reopensInARow = now - lastReopenTime < 10 * (juce::uint32) reconnectMilliseconds ? reopensInARow + 1 : 1;
    lastReopenTime = now;
    reopening = reopensInARow <= maxReopensInARow;

    if (! reopening)
        return false;

    juce::Logger::writeToLog ("Audio device: opening "
                              + (wanted.outputDeviceName.isNotEmpty() ? wanted.outputDeviceName : juce::String ("no output")) + " and "
                              + (wanted.inputDeviceName.isNotEmpty() ? wanted.inputDeviceName : juce::String ("no input"))
                              + (hasAll ? "" : " (something that was chosen isn't plugged in)"));

    // Closed first: a device that was unplugged must be opened anew, also if it has the same name.
    lastAttempt = attempt;
    deviceManager.closeAudioDevice();
    const auto error = deviceManager.setAudioDeviceSetup (wanted, hasAll && unplugged.has_value());

    if (error.isNotEmpty() || deviceManager.getCurrentAudioDevice() == nullptr)
    {
        // It may need a moment after it's plugged in: go back to what worked, and try again.
        juce::Logger::writeToLog ("Audio device: that didn't open (" + error + ")");

        if (currentWorks)
            deviceManager.setAudioDeviceSetup (current, false);

        lastReopenTime = juce::Time::getMillisecondCounter();

        if (++failedAttempts < maxFailedAttempts)
        {
            reconnect.startTimer (reconnectMilliseconds);
        }
        else
        {
            reopening = false;
            problemMessage = unpluggedMessage = "Your sound device (" + attempt.replace ("|", ", ").trimCharactersAtEnd (", ")
                                              + ") is there, but Aether can't open it. Another program may be using it. Close "
                                                "that program, then unplug the device and plug it in again, or choose another below.";
        }
    }

    return true;
}

void AudioDeviceService::forgetUnplugged()
{
    unplugged.reset();
    reopening = false;
    reconnect.stopTimer();

    if (problemMessage == unpluggedMessage)
        problemMessage.clear();

    unpluggedMessage.clear();
}

void AudioDeviceService::explainWhatIsUnplugged (bool hasOutput, bool hasInput, const juce::String& outputNow)
{
    const auto quoted = [] (const juce::String& name) { return "\"" + name + "\""; };
    const auto& chosen = unplugged->setup;
    const auto both = ! hasOutput && ! hasInput && chosen.inputDeviceName != chosen.outputDeviceName;

    const auto what = both ? quoted (chosen.outputDeviceName) + " and " + quoted (chosen.inputDeviceName) + " aren't plugged in, or are switched off."
                           : quoted (hasOutput ? chosen.inputDeviceName : chosen.outputDeviceName) + " isn't plugged in, or is switched off.";

    auto meanwhile = hasOutput ? juce::String()
                               : outputNow.isNotEmpty() ? "you hear Aether through " + quoted (outputNow)
                                                        : juce::String ("there's no sound");
    if (! hasInput)
        meanwhile << (meanwhile.isNotEmpty() ? ", and " : "") << "only MIDI can be recorded";

    const auto message = what + " For now, " + meanwhile + ". Aether uses "
                       + (both ? "them again as soon as they're back." : "it again as soon as it's back.")
                       + " To use something else instead, choose it below.";

    // Only when it's news, so that it can be dismissed.
    if (message != unpluggedMessage)
    {
        unpluggedMessage = message;
        problemMessage = message;
        juce::Logger::writeToLog ("Audio device: " + what);
    }
}

void AudioDeviceService::handleDeviceChange()
{
    if (followPluggedInDevices())
        return;

    if (deviceManager.getCurrentAudioDevice() != nullptr)
    {
        // Something is open and running: remember it as the setting to go back to.
        lastWorking = WorkingConfig { deviceManager.getCurrentAudioDeviceType(), deviceManager.getAudioDeviceSetup() };
        saveState();
        juce::Logger::writeToLog ("Audio device: " + describeCurrentDevice());
        return;
    }

    // Nothing could be opened after a change. Go back to the last setting that worked, but do it
    // after the current change has finished (the settings panel is still in the middle of it).
    if (lastWorking.has_value() && ! restorePending)
    {
        restorePending = true;
        const auto failedType = deviceManager.getCurrentAudioDeviceType();
        const auto driverError = driverErrorSource ? driverErrorSource() : juce::String();
        juce::Logger::writeToLog ("Audio device: couldn't open a " + failedType + " device"
                                  + (driverError.isNotEmpty() ? " (" + driverError + ")" : juce::String())
                                  + "; going back to the previous setting");
        juce::WeakReference<AudioDeviceService> weakThis (this);

        runDeferred ([weakThis, failedType, driverError]
        {
            if (auto* self = weakThis.get())
                self->restoreLastWorkingConfig (failedType, driverError);
        });
    }
}

bool AudioDeviceService::tryToOpen (const juce::AudioDeviceManager::AudioDeviceSetup& setup)
{
    return deviceManager.setAudioDeviceSetup (setup, true).isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr;
}

bool AudioDeviceService::tryToOpenInMono (const juce::AudioDeviceManager::AudioDeviceSetup& setup)
{
    if (setup.inputDeviceName.isEmpty())
        return false;

    auto mono = setup;
    mono.useDefaultInputChannels = false;
    mono.inputChannels.clear();
    mono.inputChannels.setBit (0);

    if (! tryToOpen (mono))
        return false;

    juce::Logger::writeToLog ("Audio device: " + setup.inputDeviceName + " opened in mono");
    return true;
}

juce::String AudioDeviceService::applySetup (const juce::AudioDeviceManager::AudioDeviceSetup& setup)
{
    const auto current = deviceManager.getAudioDeviceSetup();

    if (unplugged.has_value() && setup.outputDeviceName == current.outputDeviceName && setup.inputDeviceName == current.inputDeviceName)
    {
        // A sample rate or buffer size, chosen while something is unplugged: also for when it's back.
        unplugged->setup.sampleRate = setup.sampleRate;
        unplugged->setup.bufferSize = setup.bufferSize;
    }
    else
    {
        forgetUnplugged();
    }

    const auto error = deviceManager.setAudioDeviceSetup (setup, true);
    const auto wantsStereoInput = setup.inputDeviceName.isNotEmpty()
                               && (setup.useDefaultInputChannels || setup.inputChannels.getHighestBit() > 0);

    if ((error.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr) || (wantsStereoInput && tryToOpenInMono (setup)))
    {
        // From now on this is what's in use (see followPluggedInDevices).
        lastWorking = WorkingConfig { deviceManager.getCurrentAudioDeviceType(), deviceManager.getAudioDeviceSetup() };
        return {};
    }

    return error.isNotEmpty() ? error : juce::String ("The device didn't open.");
}

void AudioDeviceService::switchDriverType (const juce::String& typeName)
{
    if (typeName == deviceManager.getCurrentAudioDeviceType() && deviceManager.getCurrentAudioDevice() != nullptr)
        return;

    // What the user has now: the same speakers (and microphone, or none) are wanted with the new driver.
    const auto previous = deviceManager.getAudioDeviceSetup();
    forgetUnplugged();
    problemMessage.clear();

    deviceManager.setCurrentAudioDeviceType (typeName, true);   // JUCE's own guess of devices
    auto* type = deviceManager.getCurrentDeviceTypeObject();

    if (type == nullptr || deviceManager.getCurrentAudioDeviceType() != typeName)
        return;

    const auto separate = type->hasSeparateInputsAndOutputs();
    const auto outputs = type->getDeviceNames (false);
    const auto inputs = type->getDeviceNames (true);

    juce::AudioDeviceManager::AudioDeviceSetup wanted;
    wanted.outputDeviceName = outputs.contains (previous.outputDeviceName)
                                  ? previous.outputDeviceName
                                  : outputs[std::max (0, type->getDefaultDeviceIndex (false))];

    if (! separate)
        wanted.inputDeviceName = wanted.outputDeviceName;
    else if (previous.inputDeviceName.isNotEmpty())
        wanted.inputDeviceName = inputs.contains (previous.inputDeviceName)
                                     ? previous.inputDeviceName
                                     : inputs[std::max (0, type->getDefaultDeviceIndex (true))];

    wanted.sampleRate = previous.sampleRate;
    wanted.useDefaultOutputChannels = true;

    // A microphone: its first two inputs (asked for explicitly, so a mono fallback made earlier
    // doesn't stick to the next driver).
    wanted.useDefaultInputChannels = wanted.inputDeviceName.isEmpty();
    if (wanted.inputDeviceName.isNotEmpty())
        wanted.inputChannels.setRange (0, 2, true);

    // JUCE's guess worked and is what the user wants: the same devices, and the microphone in
    // stereo if it has two inputs. (JUCE adds a microphone even if the user had none, and keeps a
    // mono fallback from Exclusive Mode, which in shared mode makes the input one-sided and loud.)
    if (auto* device = deviceManager.getCurrentAudioDevice())
    {
        const auto now = deviceManager.getAudioDeviceSetup();
        const auto inputsWanted = std::min (2, device->getInputChannelNames().size());
        const auto inputsOpen = device->getActiveInputChannels().countNumberOfSetBits();

        if (! separate || (now.outputDeviceName == wanted.outputDeviceName && now.inputDeviceName == wanted.inputDeviceName
                           && (wanted.inputDeviceName.isEmpty() || inputsOpen >= inputsWanted)))
            return;
    }

    if (tryToOpen (wanted))
        return;

    // That didn't open. Often one device (typically a microphone) can't be used in this mode, or
    // the device only runs at certain sample rates in it.
    const auto firstError = currentDriverError();
    const auto canDropInput = separate && wanted.inputDeviceName.isNotEmpty();
    const auto errorNote = firstError.isNotEmpty() ? "\n\n(Error code: " + firstError + ")" : juce::String();
    juce::Logger::writeToLog ("Audio device: " + typeName + " didn't open with " + wanted.outputDeviceName + " and "
                              + (wanted.inputDeviceName.isNotEmpty() ? wanted.inputDeviceName : juce::String ("no input"))
                              + (firstError.isNotEmpty() ? " (" + firstError + ")" : juce::String()) + "; trying alternatives");

    const auto micDropped = "Your microphone (" + wanted.inputDeviceName + ") can't be used with \"" + typeName
                          + "\" (Aether tried it in stereo and mono, at every common sample rate), so it's switched off "
                            "and nothing can be recorded. Your speakers work in this mode. To record, choose "
                            "\"Windows Audio\" or \"Windows Audio (Low Latency Mode)\" as the driver: their delay is "
                            "nearly as low.";

    const auto kHzText = [] (double rate) { return juce::String (rate / 1000.0, rate == 44100.0 || rate == 88200.0 ? 1 : 0) + " kHz"; };
    const auto triedRate = wanted.sampleRate > 0.0 ? wanted.sampleRate : 48000.0;

    std::vector<double> otherRates;   // the common rates, apart from the one just tried
    for (const auto rate : { 48000.0, 44100.0, 96000.0, 88200.0 })
        if (std::abs (rate - triedRate) >= 0.5)
            otherRates.push_back (rate);

    const auto rateNote = [&] (double rate)
    {
        return "\"" + typeName + "\" only works at " + kHzText (rate) + " with these devices, so Aether switched to "
               "that sample rate.";
    };

    // 1. The microphone in mono (some USB microphones only work in mono in this mode).
    if (canDropInput && tryToOpenInMono (wanted))
        return;

    // 2. Other sample rates, keeping the microphone (in stereo, then in mono).
    for (const auto rate : otherRates)
    {
        auto atRate = wanted;
        atRate.sampleRate = rate;

        if (tryToOpen (atRate) || (canDropInput && tryToOpenInMono (atRate)))
        {
            problemMessage = rateNote (rate) + errorNote;
            juce::Logger::writeToLog ("Audio device: opened at " + juce::String (rate) + " Hz");
            return;
        }
    }

    // 3. Without the microphone: at the same rate, then at the others.
    if (canDropInput)
    {
        auto rates = otherRates;
        rates.insert (rates.begin(), triedRate);

        for (const auto rate : rates)
        {
            auto withoutInput = wanted;
            withoutInput.inputDeviceName = {};
            withoutInput.inputChannels.clear();
            withoutInput.useDefaultInputChannels = true;
            withoutInput.sampleRate = rate;

            if (tryToOpen (withoutInput))
            {
                problemMessage = micDropped
                               + (rate != triedRate ? " (The sample rate is now " + kHzText (rate) + ".)" : juce::String())
                               + errorNote;
                juce::Logger::writeToLog ("Audio device: opened without the microphone at " + juce::String (rate) + " Hz");
                return;
            }
        }
    }

    // 3. Nothing worked: back to the previous setting, with an explanation.
    restoreLastWorkingConfig (typeName, firstError);
}

void AudioDeviceService::setDriverErrorSource (std::function<juce::String()> source)
{
    driverErrorSource = std::move (source);
}

void AudioDeviceService::restoreLastWorkingConfig (const juce::String& failedTypeName, const juce::String& driverError)
{
    restorePending = false;

    if (! lastWorking.has_value() || deviceManager.getCurrentAudioDevice() != nullptr)
        return;

    const auto config = *lastWorking;

    if (deviceManager.getCurrentAudioDeviceType() != config.typeName)
        deviceManager.setCurrentAudioDeviceType (config.typeName, true);

    auto error = deviceManager.setAudioDeviceSetup (config.setup, true);

    if (error.isEmpty() && deviceManager.getCurrentAudioDevice() != nullptr)
    {
        problemMessage = explainOpenFailure (failedTypeName, describeCurrentDevice(), driverError);
        saveState();
    }
    else
    {
        lastWorking.reset();   // stop trying, or we'd retry forever
        problemMessage = "Aether couldn't open that device, and couldn't go back to your previous "
                         "settings either (" + error + "). Try choosing \"Windows Audio\" as the device type.";
    }

    // Tell everyone watching (including the settings panel) to show the restored settings.
    deviceManager.sendChangeMessage();
}

juce::String AudioDeviceService::explainOpenFailure (const juce::String& driverTypeName, const juce::String& restoredDescription,
                                                    const juce::String& driverError)
{
    const auto intro = "That device setting couldn't be opened, so Aether went back to your previous settings ("
                       + restoredDescription + ").\n\n";

    // If the driver said exactly what went wrong, explain that.
    if (const auto specific = explainDriverError (driverError); specific.isNotEmpty())
        return intro + "Windows reported that " + specific + "\n\n(Error code: " + driverError + ")";

    const auto codeNote = driverError.isNotEmpty() ? "\n\n(Error code: " + driverError + ")" : juce::String();

    if (driverTypeName.containsIgnoreCase ("Exclusive"))
        return intro
             + "In Exclusive Mode a device can't be shared, so this usually means another program "
               "(a web browser, Discord, Teams, a game...) is using it, or Windows doesn't allow "
               "exclusive control of it. To allow it: Windows Sound settings > the device > Properties > "
               "Advanced > tick \"Allow applications to take exclusive control of this device\". "
               "Some built-in microphones never work in Exclusive Mode: \"Windows Audio\" works with every device."
             + codeNote;

    if (driverTypeName.containsIgnoreCase ("ASIO"))
        return intro
             + "The ASIO driver refused to start. Another program may be using the audio interface, "
               "or the sample rate isn't supported. Close other audio programs, or check the interface's "
               "own control panel."
             + codeNote;

    return intro
         + "Another program may be using the device in exclusive mode, or it may have been unplugged."
         + codeNote;
}

} // namespace aether
