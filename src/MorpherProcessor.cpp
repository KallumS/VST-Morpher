#include "MorpherProcessor.h"
#include "ui/MorpherEditor.h"

namespace morpher
{
    namespace
    {
        constexpr int stateVersion = 1;

        juce::String percentText (float v, int)
        {
            return juce::String (juce::roundToInt (v * 100.0f)) + "%";
        }

        float percentValue (const juce::String& text)
        {
            return juce::jlimit (0.0f, 1.0f, text.retainCharacters ("0123456789.").getFloatValue() / 100.0f);
        }

        constexpr float maxGainDb = 24.0f;
        constexpr double maxRestoreWaitMs = 10000.0;

        juce::String gainId (int slot)    { return juce::String ("gain") + cornerName (slot); }

        juce::String muteId (int slot)    { return juce::String ("mute") + cornerName (slot); }
        juce::String soloId (int slot)    { return juce::String ("solo") + cornerName (slot); }

        juce::String gainText (float v, int)
        {
            const auto tenths = juce::roundToInt (v * 10.0f);
            return (tenths > 0 ? "+" : "") + juce::String ((float) tenths / 10.0f, 1) + " dB";
        }

        float gainValue (const juce::String& text)
        {
            return juce::jlimit (-maxGainDb, maxGainDb, text.retainCharacters ("0123456789.-").getFloatValue());
        }

        juce::AudioProcessorValueTreeState::ParameterLayout createLayout()
        {
            auto attributes = juce::AudioParameterFloatAttributes()
                                  .withStringFromValueFunction (percentText)
                                  .withValueFromStringFunction (percentValue);

            // Starts at corner A, so a plug-in loaded there is heard in full (decision 0006).
            juce::AudioProcessorValueTreeState::ParameterLayout layout
                   { std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "x", 1 }, "Morph X",
                                                                  juce::NormalisableRange<float> (0.0f, 1.0f), 0.0f, attributes),
                     std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { "y", 1 }, "Morph Y",
                                                                  juce::NormalisableRange<float> (0.0f, 1.0f), 1.0f, attributes) };

            auto gainAttributes = juce::AudioParameterFloatAttributes()
                                      .withStringFromValueFunction (gainText)
                                      .withValueFromStringFunction (gainValue);

            for (int s = 0; s < numSlots; ++s)
                layout.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { gainId (s), 1 },
                                                                         juce::String ("Gain ") + cornerName (s),
                                                                         juce::NormalisableRange<float> (-maxGainDb, maxGainDb, 0.1f),
                                                                         0.0f, gainAttributes));

            // Older projects have none of these: nothing muted or soloed, and linear.
            for (int s = 0; s < numSlots; ++s)
            {
                layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { muteId (s), 1 },
                                                                        juce::String ("Mute ") + cornerName (s), false));
                layout.add (std::make_unique<juce::AudioParameterBool> (juce::ParameterID { soloId (s), 1 },
                                                                        juce::String ("Solo ") + cornerName (s), false));
            }

            layout.add (std::make_unique<juce::AudioParameterChoice> (juce::ParameterID { "mix", 1 }, "Mix",
                                                                      juce::StringArray { "Linear", "Equal Power" }, 0));

            return layout;
        }
    }

    //==========================================================================
    MorpherProcessor::MorpherProcessor()
        : AudioProcessor (BusesProperties().withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                                           .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
          parameters (*this, nullptr, "PARAMETERS", createLayout())
    {
        xParam = parameters.getParameter ("x");
        yParam = parameters.getParameter ("y");
        xValue = parameters.getRawParameterValue ("x");
        yValue = parameters.getRawParameterValue ("y");
        mixParam = parameters.getParameter ("mix");

        for (int s = 0; s < numSlots; ++s)
        {
            gainParams[(size_t) s] = parameters.getParameter (gainId (s));
            gainValues[(size_t) s] = parameters.getRawParameterValue (gainId (s));
            muteParams[(size_t) s] = parameters.getParameter (muteId (s));
            soloParams[(size_t) s] = parameters.getParameter (soloId (s));
        }

        shownX = xValue->load();
        shownY = yValue->load();

        juce::addDefaultFormatsToManager (formatManager);
        startTimerHz (30);
    }

    MorpherProcessor::~MorpherProcessor()
    {
        stopTimer();
        cancelPendingUpdate();

        for (int s = 0; s < numSlots; ++s)
            if (auto old = slots[(size_t) s].swap (nullptr))
                old->removeListener (this);
    }

    //==========================================================================
    MorpherProcessor::StateAccess::StateAccess (const MorpherProcessor& p) : owner (p)
    {
        owner.stateLock.enter();

        const auto hostsAny = std::any_of (owner.slots.begin(), owner.slots.end(),
                                           [] (const Slot& s) { return s.getInstance() != nullptr; });

        if (hostsAny && ! juce::MessageManager::existsAndIsLockedByCurrentThread())
        {
            owner.stateLock.exit();
            messageLock = std::make_unique<juce::MessageManagerLock>();
            owner.stateLock.enter();
        }
    }

    MorpherProcessor::StateAccess::~StateAccess()
    {
        owner.stateLock.exit();
    }

    //==========================================================================
    bool MorpherProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
    {
        const auto out = layouts.getMainOutputChannelSet();
        return (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo())
                && layouts.getMainInputChannelSet() == out;
    }

    void MorpherProcessor::prepareToPlay (double sampleRate, int maxBlockSize)
    {
        const auto numCh = juce::jmax (1, getMainBusNumOutputChannels());
        preparedBlock = juce::jmax (1, maxBlockSize);

        dry    .setSize (numCh, preparedBlock);
        lateDry.setSize (numCh, preparedBlock);
        mixed  .setSize (numCh, preparedBlock);
        slotOut.setSize (numCh, preparedBlock);
        weights.allocate ((size_t) (numSlots * preparedBlock), true);
        chunkMidi.ensureSize (midiBytes);
        bypassDelay.prepare (numCh, (int) std::ceil (sampleRate * 2.0) + preparedBlock,
                             juce::roundToInt (sampleRate * joinSeconds));

        for (auto* smooth : { &smoothX, &smoothY, &smoothPower, &soloMix, &bypassMix, &restoreFade })
            smooth->reset (sampleRate, joinSeconds);

        for (auto* each : { &smoothGain, &smoothSolo })
            for (auto& smooth : *each)
                smooth.reset (sampleRate, joinSeconds);

        fresh = true;

        const StateAccess access (*this);

        for (auto& slot : slots)
            slot.prepare (sampleRate, preparedBlock, numCh, isNonRealtime());

        updateLatency();
    }

    void MorpherProcessor::releaseResources()
    {
        const StateAccess access (*this);

        for (auto& slot : slots)
            slot.release();
    }

    void MorpherProcessor::reset()
    {
        for (auto& slot : slots)
            slot.reset();

        // The rest is the audio thread's, which does it at its next block.
        fresh = true;
    }

    void MorpherProcessor::setNonRealtime (bool isNonRealtime) noexcept
    {
        AudioProcessor::setNonRealtime (isNonRealtime);

        for (auto& slot : slots)
            slot.setNonRealtime (isNonRealtime);
    }

    double MorpherProcessor::getTailLengthSeconds() const
    {
        // Some hosts ask from the audio thread, so this never waits on a lock.
        return tailSeconds.load();
    }

    //==========================================================================
    void MorpherProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        render (buffer, midi, false);
    }

    void MorpherProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi)
    {
        render (buffer, midi, true);
    }

    static std::array<bool, numSlots> readSwitches (const std::array<juce::RangedAudioParameter*, numSlots>& params) noexcept
    {
        std::array<bool, numSlots> on {};

        for (size_t s = 0; s < numSlots; ++s)
            on[s] = params[s]->getValue() >= 0.5f;

        return on;
    }

    std::array<bool, numSlots> MorpherProcessor::getMutes() const noexcept   { return readSwitches (muteParams); }
    std::array<bool, numSlots> MorpherProcessor::getSolos() const noexcept   { return readSwitches (soloParams); }

    std::array<Silence, numSlots> MorpherProcessor::getSilences() const noexcept
    {
        return silences (getMutes(), getSolos());
    }

    std::array<float, numSlots> MorpherProcessor::getShares (float x, float y) const noexcept
    {
        const auto solo = getSolos();
        return anySoloed (solo) ? soloWeights (getMutes(), solo, false) : weightsAt (x, y);
    }

    void MorpherProcessor::snapToTargets()
    {
        smoothX.setCurrentAndTargetValue (smoothX.getTargetValue());
        smoothY.setCurrentAndTargetValue (smoothY.getTargetValue());
        smoothPower.setCurrentAndTargetValue (smoothPower.getTargetValue());
        bypassMix.setCurrentAndTargetValue (bypassMix.getTargetValue());
        restoreFade.setCurrentAndTargetValue (restoreFade.getTargetValue());

        soloMix.setCurrentAndTargetValue (soloMix.getTargetValue());

        for (auto* each : { &smoothGain, &smoothSolo })
            for (auto& smooth : *each)
                smooth.setCurrentAndTargetValue (smooth.getTargetValue());

        bypassDelay.reset();
    }

    void MorpherProcessor::render (juce::AudioBuffer<float>& buffer, const juce::MidiBuffer& midi, bool bypassed)
    {
        juce::ScopedNoDenormals noDenormals;

        const auto numCh = juce::jmin (getMainBusNumOutputChannels(), dry.getNumChannels(), buffer.getNumChannels());
        const auto total = buffer.getNumSamples();

        if (preparedBlock == 0 || numCh == 0)
            return;

        if (! restoring.load())
            gaveUpWaiting = false;
        else if (isNonRealtime())
            waitForRestore();

        smoothX.setTargetValue (xValue->load (std::memory_order_relaxed));
        smoothY.setTargetValue (yValue->load (std::memory_order_relaxed));
        smoothPower.setTargetValue (isEqualPower() ? 1.0f : 0.0f);
        bypassMix.setTargetValue (bypassed ? 1.0f : 0.0f);
        restoreFade.setTargetValue (restoring.load() ? 0.0f : 1.0f);

        const auto mute = getMutes(), solo = getSolos();

        for (size_t s = 0; s < numSlots; ++s)
            smoothGain[s].setTargetValue (mute[s]
                                              ? 0.0f
                                              : juce::Decibels::decibelsToGain (gainValues[s]->load (std::memory_order_relaxed)));

        if (anySoloed (solo))
        {
            const auto target = soloWeights (mute, solo, isEqualPower());
            const auto unheard = soloMix.getCurrentValue() <= 0.0f;

            for (size_t s = 0; s < numSlots; ++s)
                unheard ? smoothSolo[s].setCurrentAndTargetValue (target[s])
                        : smoothSolo[s].setTargetValue (target[s]);

            soloMix.setTargetValue (1.0f);
        }
        else
        {
            // The soloed weights stay where they were while the pad's take
            // over, or the sound would dip on the way.
            soloMix.setTargetValue (0.0f);
        }

        if (fresh.exchange (false))
            snapToTargets();

        auto* host = getPlayHead();
        const auto latency = getLatencySamples();

        // A host may send more than it promised; take it in pieces we can hold.
        for (int start = 0; start < total; start += preparedBlock)
        {
            const auto num = juce::jmin (preparedBlock, total - start);
            const juce::MidiBuffer* chunk = &midi;

            if (total > preparedBlock)
            {
                chunkMidi.clear();
                chunkMidi.addEvents (midi, start, num, -start);
                chunk = &chunkMidi;
            }

            for (int ch = 0; ch < numCh; ++ch)
            {
                dry    .copyFrom (ch, 0, buffer, ch, start, num);
                lateDry.copyFrom (ch, 0, buffer, ch, start, num);
            }

            // The dry sound is always kept in time with the plug-ins, and the
            // plug-ins always run, bypassed or not. So either can take over
            // from the other at any moment, with no gap, nothing old left in
            // a delay, and no note left hanging (decision 0016).
            bypassDelay.process (lateDry, 0, num, latency);

            for (int i = 0; i < num; ++i)
            {
                const auto x = smoothX.getNextValue(), y = smoothY.getNextValue();
                const auto w = mixWeightsAt (x, y, smoothPower.getNextValue());

                const auto toSolo = soloMix.getNextValue();

                for (int s = 0; s < numSlots; ++s)
                {
                    const auto pad = w[(size_t) s];
                    const auto soloed = smoothSolo[(size_t) s].getNextValue();
                    weights[s * preparedBlock + i] = (pad + (soloed - pad) * toSolo) * smoothGain[(size_t) s].getNextValue();
                }
            }

            mixed.clear();

            for (int s = 0; s < numSlots; ++s)
            {
                // Every corner runs all the time, heard or not, so its tail
                // and timing are right the moment you move towards it.
                slots[(size_t) s].process (dry, 0, num, numCh, *chunk, host, slotOut);

                const auto* w = weights.get() + s * preparedBlock;

                if (juce::FloatVectorOperations::findMaximum (w, num) <= 0.0f)
                    continue;

                for (int ch = 0; ch < numCh; ++ch)
                    juce::FloatVectorOperations::addWithMultiply (mixed.getWritePointer (ch),
                                                                  slotOut.getReadPointer (ch), w, num);
            }

            restoreFade.applyGain (mixed, num);

            if (bypassMix.isSmoothing())
            {
                for (int i = 0; i < num; ++i)
                {
                    const auto b = bypassMix.getNextValue();

                    for (int ch = 0; ch < numCh; ++ch)
                        buffer.setSample (ch, start + i, mixed.getSample (ch, i) * (1.0f - b) + lateDry.getSample (ch, i) * b);
                }
            }
            else
            {
                const auto& heard = bypassed ? lateDry : mixed;

                for (int ch = 0; ch < numCh; ++ch)
                    buffer.copyFrom (ch, start, heard, ch, 0, num);
            }
        }

        for (int ch = numCh; ch < buffer.getNumChannels(); ++ch)
            buffer.clear (ch, 0, total);

        shownX.store (smoothX.getCurrentValue(), std::memory_order_relaxed);
        shownY.store (smoothY.getCurrentValue(), std::memory_order_relaxed);
    }

    //==========================================================================
    void MorpherProcessor::updateLatency()
    {
        int longest = 0;
        int longestSlot = -1;

        for (int s = 0; s < numSlots; ++s)
        {
            const auto l = slots[(size_t) s].getPluginLatency();

            if (l > longest)
            {
                longest = l;
                longestSlot = s;
            }
        }

        const auto capacity = slots[0].getDelayCapacity();

        if (capacity > 1 && longest > capacity - 1)
        {
            setNotice ({ getPluginName (longestSlot) + " in " + cornerName (longestSlot)
                           + " delays its sound by more than 2 seconds. Morpher can line up at most 2 seconds,"
                             " so the corners will be out of time.",
                         true, {}, {} });
            longest = capacity - 1;
        }

        double tail = 0.0;

        for (auto& slot : slots)
        {
            slot.setDelay (juce::jmax (0, longest - slot.getPluginLatency()));

            if (auto* p = slot.getInstance())
                tail = juce::jmax (tail, p->getTailLengthSeconds());
        }

        tailSeconds = tail;

        if (longest != getLatencySamples())
            setLatencySamples (longest);
    }

    void MorpherProcessor::audioProcessorChanged (AudioProcessor*, const juce::AudioProcessorListener::ChangeDetails& details)
    {
        if (details.latencyChanged)
            latencyDirty = true;

        if (details.nonParameterStateChanged || details.programChanged)
            stateDirty = true;

        wakeMessageThread();
    }

    void MorpherProcessor::audioProcessorParameterChanged (AudioProcessor*, int, float)
    {
        // A hosted plug-in's settings changed, so the project has unsaved changes.
        stateDirty = true;
        wakeMessageThread();
    }

    void MorpherProcessor::wakeMessageThread()
    {
        // A hosted plug-in can say so from the audio thread, where posting a
        // message could allocate or call the system. There, the flag is
        // enough: the timer finds it.
        if (juce::MessageManager::existsAndIsCurrentThread())
            triggerAsyncUpdate();
    }

    void MorpherProcessor::timerCallback()
    {
        if (latencyDirty.load() || stateDirty.load())
            handleAsyncUpdate();
    }

    void MorpherProcessor::handleAsyncUpdate()
    {
        applyPendingState();

        if (latencyDirty.exchange (false))
            updateLatency();

        if (stateDirty.exchange (false))
            updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true));
    }

    //==========================================================================
    MorpherProcessor::SlotStatus MorpherProcessor::getStatus (int s) const    { return info[(size_t) s].status; }
    juce::PluginDescription MorpherProcessor::getDescription (int s) const   { return info[(size_t) s].description; }
    juce::AudioPluginInstance* MorpherProcessor::getInstance (int s) const   { return slots[(size_t) s].getInstance(); }
    juce::String MorpherProcessor::getProblem (int s) const                  { return info[(size_t) s].problem; }

    juce::String MorpherProcessor::getPluginName (int s) const
    {
        if (! juce::isPositiveAndBelow (s, numSlots) || info[(size_t) s].status == SlotStatus::empty)
            return {};

        return info[(size_t) s].description.name;
    }

    juce::OwnedArray<juce::PluginDescription> MorpherProcessor::findPluginsIn (const juce::File& file)
    {
        juce::OwnedArray<juce::PluginDescription> found;
        const auto path = file.getFullPathName();

        for (auto* format : formatManager.getFormats())
            if (format->fileMightContainThisPluginType (path))
                format->findAllTypesForFile (found, path);

        return found;
    }

    juce::PluginDescription MorpherProcessor::locateMoved (const juce::PluginDescription& d) const
    {
        const juce::File original (d.fileOrIdentifier);

        if (! juce::File::isAbsolutePath (d.fileOrIdentifier) || original.exists())
            return d;

        // The plug-in may have moved, or the project come from another
        // computer: look for the same file in the usual places.
        for (auto* format : formatManager.getFormats())
        {
            if (format->getName() != d.pluginFormatName)
                continue;

            const auto search = format->getDefaultLocationsToSearch();

            for (int i = 0; i < search.getNumPaths(); ++i)
            {
                const auto dir = search[i];
                juce::Array<juce::File> candidates { dir.getChildFile (original.getFileName()) };

                for (const auto& sub : dir.findChildFiles (juce::File::findDirectories, false))
                    if (! sub.hasFileExtension (original.getFileExtension()))
                        candidates.add (sub.getChildFile (original.getFileName()));

                for (const auto& c : candidates)
                {
                    if (c.exists())
                    {
                        auto moved = d;
                        moved.fileOrIdentifier = c.getFullPathName();
                        return moved;
                    }
                }
            }
        }

        return d;
    }

    std::unique_ptr<juce::AudioPluginInstance> MorpherProcessor::takeOut (int s, std::unique_ptr<juce::AudioPluginInstance> next)
    {
        forgetUndo (s);
        slotListeners.call ([s] (SlotListener& l) { l.slotWillChange (s); });

        if (next != nullptr)
            next->addListener (this);

        auto old = slots[(size_t) s].swap (std::move (next));

        if (old != nullptr)
            old->removeListener (this);

        return old;
    }

    juce::String MorpherProcessor::load (int s, const juce::PluginDescription& d, const juce::MemoryBlock* state)
    {
        JUCE_ASSERT_MESSAGE_THREAD
        juce::String error;

        {
            const juce::ScopedLock sl (stateLock);
            error = loadUnlocked (s, d, state, false);
        }

        userChangedSlots();
        return error;
    }

    juce::String MorpherProcessor::loadUnlocked (int s, const juce::PluginDescription& wanted,
                                                 const juce::MemoryBlock* state, bool keepIfMissing)
    {
        jassert (juce::isPositiveAndBelow (s, numSlots));
        auto& slotInfo = info[(size_t) s];

        // The same plug-in already here only needs its settings.
        if (auto* current = slots[(size_t) s].getInstance())
        {
            if (state != nullptr && slotInfo.description.isDuplicateOf (wanted))
            {
                forgetUndo (s);
                current->setStateInformation (state->getData(), (int) state->getSize());
                return {};
            }
        }

        const auto d = locateMoved (wanted);
        const auto name = wanted.name.isNotEmpty() ? wanted.name : juce::File (wanted.fileOrIdentifier).getFileNameWithoutExtension();
        const auto rate  = getSampleRate() > 0.0 ? getSampleRate() : 44100.0;
        const auto block = getBlockSize() > 0 ? getBlockSize() : 512;

        juce::String error;
        std::unique_ptr<juce::AudioPluginInstance> instance;

        if (juce::File::isAbsolutePath (d.fileOrIdentifier) && ! juce::File (d.fileOrIdentifier).exists())
            error = "The file isn't there: " + d.fileOrIdentifier;
        else
            instance = formatManager.createPluginInstance (d, rate, block, error);

        if (instance == nullptr)
        {
            if (keepIfMissing)
            {
                auto old = takeOut (s, nullptr);
                slotInfo.status      = SlotStatus::missing;
                slotInfo.description = wanted;
                slotInfo.keptState   = state != nullptr ? *state : juce::MemoryBlock();
                slotInfo.problem     = error;
                updateLatency();
                slots[(size_t) s].discard (std::move (old));
            }

            return "Couldn't open " + name + ". Check that it's a 64-bit VST3 plug-in and that it opens on its own in your DAW.";
        }

        if (state != nullptr && state->getSize() > 0)
            instance->setStateInformation (state->getData(), (int) state->getSize());

        // Keep the description it was opened from: the instance's own names
        // the binary inside the bundle, which can't be opened again.
        auto loaded = d;
        if (loaded.name.isEmpty())
            loaded.name = instance->getName();

        auto old = takeOut (s, std::move (instance));

        slotInfo.status      = SlotStatus::loaded;
        slotInfo.description = loaded;
        slotInfo.keptState.reset();
        slotInfo.problem.clear();

        // Line the corners up before letting the old one go, which can take a while.
        updateLatency();
        slots[(size_t) s].discard (std::move (old));
        return {};
    }

    void MorpherProcessor::remove (int s)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        {
            const juce::ScopedLock sl (stateLock);
            removeUnlocked (s);
        }

        userChangedSlots();
    }

    void MorpherProcessor::removeUnlocked (int s)
    {
        auto old = takeOut (s, nullptr);
        info[(size_t) s] = {};
        updateLatency();
        slots[(size_t) s].discard (std::move (old));
    }

    SlotContents MorpherProcessor::capture (int s) const
    {
        const juce::ScopedLock sl (stateLock);
        return captureUnlocked (s);
    }

    SlotContents MorpherProcessor::captureUnlocked (int s) const
    {
        SlotContents c;
        const auto& slotInfo = info[(size_t) s];

        if (slotInfo.status == SlotStatus::empty)
            return c;

        c.hasPlugin = true;
        c.description = slotInfo.description;

        if (auto* p = slots[(size_t) s].getInstance())
            p->getStateInformation (c.state);
        else
            c.state = slotInfo.keptState;

        return c;
    }

    void MorpherProcessor::restore (int s, const SlotContents& c)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        {
            const juce::ScopedLock sl (stateLock);

            if (c.hasPlugin)
                loadUnlocked (s, c.description, &c.state, true);
            else
                removeUnlocked (s);
        }

        userChangedSlots();
    }

    juce::String MorpherProcessor::loadWithUndo (int s, const juce::PluginDescription& d)
    {
        const auto before = capture (s);
        const auto error = load (s, d, nullptr);

        if (error.isNotEmpty())
            setNotice ({ error, true, {}, {} });
        else if (before.hasPlugin)
            setNotice ({ "Replaced " + before.description.name + " in " + cornerName (s) + " with " + getPluginName (s) + ".",
                         false, "Undo", [this, s, before] { restore (s, before); }, s });

        return error;
    }

    void MorpherProcessor::removeWithUndo (int s)
    {
        const auto before = capture (s);

        if (! before.hasPlugin)
            return;

        remove (s);
        setNotice ({ "Removed " + before.description.name + " from " + cornerName (s) + ".",
                     false, "Undo", [this, s, before] { restore (s, before); }, s });
    }

    //==========================================================================
    void MorpherProcessor::setNotice (Notice n)
    {
        notice = std::move (n);
        changes.sendChangeMessage();
    }

    void MorpherProcessor::runNoticeAction()
    {
        // The action lives in the notice that dismissing clears, so take it out first.
        auto action = std::move (notice.action);
        dismissNotice();
        juce::NullCheckedInvocation::invoke (action);
    }

    void MorpherProcessor::dismissNotice()
    {
        notice = {};
        changes.sendChangeMessage();
    }

    void MorpherProcessor::forgetUndo (int s)
    {
        if (notice.slot == s)
            dismissNotice();
    }

    void MorpherProcessor::slotsChanged()
    {
        changes.sendChangeMessage();
    }

    void MorpherProcessor::userChangedSlots()
    {
        // The project now has unsaved changes.
        updateHostDisplay (juce::AudioProcessorListener::ChangeDetails().withNonParameterStateChanged (true));
        slotsChanged();
    }

    //==========================================================================
    std::unique_ptr<juce::XmlElement> MorpherProcessor::createStateXml()
    {
        auto xml = std::make_unique<juce::XmlElement> ("MORPHER");
        xml->setAttribute ("version", stateVersion);

        if (auto params = parameters.copyState().createXml())
            xml->addChildElement (params.release());

        for (int s = 0; s < numSlots; ++s)
        {
            const auto c = captureUnlocked (s);

            if (! c.hasPlugin)
                continue;

            auto* slotXml = xml->createNewChildElement ("SLOT");
            slotXml->setAttribute ("index", s);
            slotXml->addChildElement (c.description.createXml().release());
            slotXml->createNewChildElement ("STATE")->addTextElement (c.state.toBase64Encoding());
        }

        return xml;
    }

    void MorpherProcessor::getStateInformation (juce::MemoryBlock& dest)
    {
        // A state not yet applied is still the state: never save over it with less.
        auto pending = [this]
        {
            const juce::ScopedLock sl (stateLock);
            return pendingState;
        };

        // Looked at first without the message thread, which may be busy applying it.
        if (auto state = pending())
        {
            copyXmlToBinary (*state, dest);
            return;
        }

        const StateAccess access (*this);
        const auto state = pending();

        if (state != nullptr)
            copyXmlToBinary (*state, dest);
        else
            copyXmlToBinary (*createStateXml(), dest);
    }

    void MorpherProcessor::setStateInformation (const void* data, int size)
    {
        auto xml = getXmlFromBinary (data, size);

        if (xml == nullptr || ! xml->hasTagName ("MORPHER"))
            return;

        auto* mm = juce::MessageManager::getInstanceWithoutCreating();
        const auto onMessageThread = mm != nullptr && mm->isThisTheMessageThread();

        {
            const juce::ScopedLock sl (stateLock);
            pendingState = std::move (xml);

            if (! onMessageThread)
            {
                // Until it's applied, what the corners hold isn't the project:
                // keep it from being heard.
                restored.reset();
                restoring = true;
            }
        }

        // Plug-ins can only be opened on the message thread.
        if (onMessageThread)
            applyPendingState();
        else
            triggerAsyncUpdate();
    }

    void MorpherProcessor::applyPendingState()
    {
        JUCE_ASSERT_MESSAGE_THREAD
        std::shared_ptr<const juce::XmlElement> toApply;

        {
            const juce::ScopedLock sl (stateLock);
            toApply = pendingState;
        }

        if (toApply == nullptr)
            return;

        applyState (*toApply);

        const juce::ScopedLock sl (stateLock);

        // Another may have arrived meanwhile, with its own update on the way.
        if (pendingState == toApply)
        {
            pendingState.reset();
            restoring = false;
            restored.signal();
        }
    }

    void MorpherProcessor::waitForRestore()
    {
        // Rendering offline, silence would be written into the file, so wait
        // for the plug-ins. Not for ever: the host's message thread may itself
        // be waiting for this render.
        if (auto* mm = juce::MessageManager::getInstanceWithoutCreating(); mm != nullptr && mm->isThisTheMessageThread())
            applyPendingState();
        else if (! gaveUpWaiting)
            gaveUpWaiting = ! restored.wait (maxRestoreWaitMs);

        if (! restoring.load())
            fresh = true;
    }

    void MorpherProcessor::applyState (const juce::XmlElement& xml)
    {
        JUCE_ASSERT_MESSAGE_THREAD

        if (auto* params = xml.getChildByName (parameters.state.getType()))
            parameters.replaceState (juce::ValueTree::fromXml (*params));

        // The whole project is replaced, so an earlier Undo belongs to another one.
        if (notice.slot >= 0)
            dismissNotice();

        juce::StringArray missing;

        {
            const juce::ScopedLock sl (stateLock);

            for (int s = 0; s < numSlots; ++s)
            {
                const juce::XmlElement* slotXml = nullptr;

                for (auto* child : xml.getChildWithTagNameIterator ("SLOT"))
                    if (child->getIntAttribute ("index", -1) == s)
                        slotXml = child;

                const auto* pluginXml = slotXml != nullptr ? slotXml->getChildByName ("PLUGIN") : nullptr;
                juce::PluginDescription d;

                if (pluginXml == nullptr || ! d.loadFromXml (*pluginXml))
                {
                    if (info[(size_t) s].status != SlotStatus::empty)
                        removeUnlocked (s);

                    continue;
                }

                juce::MemoryBlock state;
                state.fromBase64Encoding (slotXml->getChildElementAllSubText ("STATE", {}));

                if (loadUnlocked (s, d, &state, true).isNotEmpty())
                    missing.add (d.name + " (" + cornerName (s) + ")");
            }
        }

        if (! missing.isEmpty())
            setNotice ({ "Couldn't open " + missing.joinIntoString (", ") + ". "
                           + (missing.size() == 1 ? "Its settings are kept and come back when it's installed,"
                                                    " or choose another plug-in in its place."
                                                  : "Their settings are kept and come back when they're installed,"
                                                    " or choose other plug-ins in their place."),
                         true, {}, {} });

        slotsChanged();
    }

    //==========================================================================
    juce::AudioProcessorEditor* MorpherProcessor::createEditor()
    {
        return new MorpherEditor (*this);
    }
}
