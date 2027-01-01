#include <juce_audio_processors/juce_audio_processors.h>
#include "MorpherProcessor.h"

#include <thread>

using namespace morpher;

/** Loads the test plug-in (out = in * gain, delayed by latency) into
    Morpher's corners and checks what comes out. */
struct ProcessorTests final : juce::UnitTest
{
    ProcessorTests() : juce::UnitTest ("Hosting and morphing real VST3s", "Morpher") {}

    static constexpr double rate = 48000.0;
    static constexpr int block = 256;

    /** Pumps the message loop, as a host's would, for latency changes and the like. */
    static void pump()
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (30);
    }

    /** Loads the test plug-in into a corner and sets its gain and latency, as
        you would in its own window. */
    juce::String loadTest (MorpherProcessor& p, int slot, float gain, int latency)
    {
        const auto error = p.load (slot, testPlugin (p));

        if (auto* inst = p.getInstance (slot))
        {
            for (auto* param : inst->getParameters())
            {
                if (param->getName (32) == "Gain")     param->setValueNotifyingHost (gain);
                if (param->getName (32) == "Latency")  param->setValueNotifyingHost ((float) latency / 4000.0f);
            }
        }

        pump();
        return error;
    }

    juce::PluginDescription testPlugin (MorpherProcessor& p)
    {
        auto found = p.findPluginsIn (juce::File (MORPHER_TEST_PLUGIN));
        expectEquals (found.size(), 1, "the test plug-in should hold one plug-in");
        return found.isEmpty() ? juce::PluginDescription() : *found[0];
    }

    static void moveTo (MorpherProcessor& p, float x, float y)
    {
        p.getXParameter().setValueNotifyingHost (x);
        p.getYParameter().setValueNotifyingHost (y);
    }

    /** Feeds a constant and returns the last output sample, once smoothing and delays have settled. */
    static float settle (MorpherProcessor& p, float input = 1.0f, int channel = 0)
    {
        juce::AudioBuffer<float> buffer (p.getMainBusNumOutputChannels(), block);
        juce::MidiBuffer midi;

        for (int i = 0; i < 20; ++i)
        {
            for (int ch = 0; ch < buffer.getNumChannels(); ++ch)
                juce::FloatVectorOperations::fill (buffer.getWritePointer (ch), input, block);

            p.processBlock (buffer, midi);
        }

        return buffer.getSample (channel, block - 1);
    }

    /** Sends one impulse and returns where every non-zero output sample lands. */
    static std::vector<std::pair<int, float>> impulse (MorpherProcessor& p, int length)
    {
        p.reset();
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;
        std::vector<std::pair<int, float>> hits;

        for (int start = 0; start < length; start += block)
        {
            buffer.clear();

            if (start == 0)
                buffer.setSample (0, 0, 1.0f);

            p.processBlock (buffer, midi);

            for (int i = 0; i < block; ++i)
                if (std::abs (buffer.getSample (0, i)) > 1.0e-6f)
                    hits.emplace_back (start + i, buffer.getSample (0, i));
        }

        return hits;
    }

    void prepare (MorpherProcessor& p, int numChannels = 2)
    {
        const auto set = juce::AudioChannelSet::canonicalChannelSet (numChannels);
        juce::AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (set);
        layout.outputBuses.add (set);
        expect (p.setBusesLayout (layout));
        p.setRateAndBufferSizeDetails (rate, block);
        p.prepareToPlay (rate, block);
    }

    /** Runs constant input through and returns everything that came out on the left. */
    static std::vector<float> run (MorpherProcessor& p, float input, int blocks, bool bypassed = false)
    {
        std::vector<float> out;
        juce::AudioBuffer<float> buffer (2, block);
        juce::MidiBuffer midi;

        for (int b = 0; b < blocks; ++b)
        {
            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill (buffer.getWritePointer (ch), input, block);

            bypassed ? p.processBlockBypassed (buffer, midi) : p.processBlock (buffer, midi);
            out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
        }

        return out;
    }

    static float lowest (const std::vector<float>& v)     { return *std::min_element (v.begin(), v.end()); }
    static float highest (const std::vector<float>& v)    { return *std::max_element (v.begin(), v.end()); }

    static float biggestStep (const std::vector<float>& v)
    {
        float most = 0.0f;
        for (size_t i = 1; i < v.size(); ++i)
            most = juce::jmax (most, std::abs (v[i] - v[i - 1]));
        return most;
    }

    static void setGain (MorpherProcessor& p, int slot, float db)
    {
        p.getGainParameter (slot).setValueNotifyingHost (p.getGainParameter (slot).convertTo0to1 (db));
    }

    void runTest() override
    {
        beginTest ("The test plug-in was built");
        expect (juce::File (MORPHER_TEST_PLUGIN).exists(), MORPHER_TEST_PLUGIN);

        beginTest ("New: every corner empty, it passes the sound through, starting at A");
        {
            MorpherProcessor p;
            prepare (p);
            expectEquals (p.getXParameter().getValue(), 0.0f);
            expectEquals (p.getYParameter().getValue(), 1.0f);
            expectWithinAbsoluteError (settle (p, 0.7f), 0.7f, 1.0e-6f);
            expectEquals (p.getLatencySamples(), 0);
        }

        beginTest ("Each corner is heard alone at its corner, and mixed between");
        {
            MorpherProcessor p;
            prepare (p);
            expect (loadTest (p, cornerA, 0.5f, 0).isEmpty());
            expect (loadTest (p, cornerB, 0.25f, 0).isEmpty());
            expect (p.getStatus (cornerA) == MorpherProcessor::SlotStatus::loaded);
            expectEquals (p.getPluginName (cornerA), juce::String ("Morpher Test Gain"));

            moveTo (p, 0.0f, 1.0f);   expectWithinAbsoluteError (settle (p), 0.5f,  1.0e-5f);
            moveTo (p, 1.0f, 1.0f);   expectWithinAbsoluteError (settle (p), 0.25f, 1.0e-5f);
            moveTo (p, 0.0f, 0.0f);   expectWithinAbsoluteError (settle (p), 1.0f,  1.0e-5f);   // C is empty: dry
            moveTo (p, 0.5f, 1.0f);   expectWithinAbsoluteError (settle (p), 0.375f, 1.0e-5f);
            moveTo (p, 0.5f, 0.5f);   expectWithinAbsoluteError (settle (p), 0.25f * (0.5f + 0.25f + 1.0f + 1.0f), 1.0e-5f);
            expectWithinAbsoluteError (settle (p, 1.0f, 1), 0.6875f, 1.0e-5f, "the right channel too");
        }

        beginTest ("Corners are lined up in time with the slowest, and the host is told");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 0);
            loadTest (p, cornerB, 0.25f, 100);

            expectEquals (p.getLatencySamples(), 100);
            expectEquals (p.getSlotDelay (cornerA), 100);
            expectEquals (p.getSlotDelay (cornerB), 0);
            expectEquals (p.getSlotDelay (cornerC), 100);

            moveTo (p, 0.5f, 0.5f);
            settle (p, 0.0f);
            const auto hits = impulse (p, 2048);
            expectEquals ((int) hits.size(), 1, "one click in, one click out: no echoes");

            if (! hits.empty())
            {
                expectEquals (hits[0].first, 100);
                expectWithinAbsoluteError (hits[0].second, 0.6875f, 1.0e-5f);
            }

            p.remove (cornerB);
            expectEquals (p.getLatencySamples(), 0, "the delay goes when the slow plug-in does");
        }

        beginTest ("Bypassed, the dry sound keeps the same delay");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerB, 1.0f, 64);
            juce::AudioBuffer<float> buffer (2, block);
            juce::MidiBuffer midi;
            buffer.clear();
            buffer.setSample (0, 0, 1.0f);
            p.processBlockBypassed (buffer, midi);
            expectEquals (buffer.getSample (0, 0), 0.0f);
            expectEquals (buffer.getSample (0, 64), 1.0f);
        }

        beginTest ("A host block longer than promised is taken in pieces");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 0);
            settle (p);
            juce::AudioBuffer<float> big (2, block * 4 + 17);
            juce::MidiBuffer midi;

            for (int ch = 0; ch < 2; ++ch)
                juce::FloatVectorOperations::fill (big.getWritePointer (ch), 1.0f, big.getNumSamples());

            p.processBlock (big, midi);
            expectWithinAbsoluteError (big.getSample (0, 0), 0.5f, 1.0e-5f);
            expectWithinAbsoluteError (big.getSample (1, big.getNumSamples() - 1), 0.5f, 1.0e-5f);
        }

        beginTest ("Mono works too");
        {
            MorpherProcessor p;
            prepare (p, 1);
            loadTest (p, cornerA, 0.5f, 0);
            expectWithinAbsoluteError (settle (p), 0.5f, 1.0e-5f);
        }

        beginTest ("Only mono and stereo, the same in as out");
        {
            MorpherProcessor p;
            juce::AudioProcessor::BusesLayout l;
            l.inputBuses.add (juce::AudioChannelSet::stereo());
            l.outputBuses.add (juce::AudioChannelSet::mono());
            expect (! p.checkBusesLayoutSupported (l));
            l.inputBuses.getReference (0) = juce::AudioChannelSet::create5point1();
            l.outputBuses.getReference (0) = juce::AudioChannelSet::create5point1();
            expect (! p.checkBusesLayoutSupported (l));
        }

        beginTest ("Saving and reopening gives back the plug-ins, their settings and the pad");
        {
            juce::MemoryBlock saved;

            {
                MorpherProcessor p;
                prepare (p);
                loadTest (p, cornerA, 0.5f, 0);
                loadTest (p, cornerD, 0.25f, 32);
                moveTo (p, 0.3f, 0.6f);
                p.getStateInformation (saved);
            }

            MorpherProcessor q;
            prepare (q);
            q.setStateInformation (saved.getData(), (int) saved.getSize());
            pump();

            expect (q.getStatus (cornerA) == MorpherProcessor::SlotStatus::loaded);
            expect (q.getStatus (cornerB) == MorpherProcessor::SlotStatus::empty);
            expect (q.getStatus (cornerD) == MorpherProcessor::SlotStatus::loaded);
            expectWithinAbsoluteError (q.getXParameter().getValue(), 0.3f, 1.0e-4f);
            expectWithinAbsoluteError (q.getYParameter().getValue(), 0.6f, 1.0e-4f);
            expectEquals (q.getLatencySamples(), 32);

            const auto w = weightsAt (0.3f, 0.6f);
            const auto expected = w[cornerA] * 0.5f + w[cornerB] + w[cornerC] + w[cornerD] * 0.25f;
            expectWithinAbsoluteError (settle (q), expected, 1.0e-4f);
        }

        beginTest ("A plug-in that isn't installed is kept, said so, and saved again unchanged");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 0);

            juce::MemoryBlock saved;
            p.getStateInformation (saved);
            auto xml = juce::AudioProcessor::getXmlFromBinary (saved.getData(), (int) saved.getSize());
            auto* plugin = xml->getChildByName ("SLOT")->getChildByName ("PLUGIN");
            plugin->setAttribute ("file", "/nowhere/Gone.vst3");
            plugin->setAttribute ("name", "Gone");
            juce::MemoryBlock broken;
            juce::AudioProcessor::copyXmlToBinary (*xml, broken);

            MorpherProcessor q;
            prepare (q);
            q.setStateInformation (broken.getData(), (int) broken.getSize());
            expect (q.getStatus (cornerA) == MorpherProcessor::SlotStatus::missing);
            expect (q.getNotice().isWarning);
            expect (q.getNotice().text.contains ("Gone"), q.getNotice().text);
            expect (q.getNotice().text.contains ("kept"), q.getNotice().text);
            expectWithinAbsoluteError (settle (q, 0.8f), 0.8f, 1.0e-6f, "a missing corner passes the sound through");

            juce::MemoryBlock again;
            q.getStateInformation (again);
            auto xml2 = juce::AudioProcessor::getXmlFromBinary (again.getData(), (int) again.getSize());
            auto* slot2 = xml2->getChildByName ("SLOT");
            expect (slot2 != nullptr && slot2->getChildByName ("PLUGIN")->getStringAttribute ("name") == "Gone");
            expectEquals (slot2->getChildElementAllSubText ("STATE", {}),
                          xml->getChildByName ("SLOT")->getChildElementAllSubText ("STATE", {}),
                          "its settings are saved unchanged");
        }

        beginTest ("Remove can be undone, settings and all");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 0);

            p.removeWithUndo (cornerA);
            expect (p.getStatus (cornerA) == MorpherProcessor::SlotStatus::empty);
            expectEquals (p.getNotice().actionName, juce::String ("Undo"));
            expect (! p.getNotice().isWarning);
            expectWithinAbsoluteError (settle (p), 1.0f, 1.0e-6f);

            p.runNoticeAction();
            expect (p.getStatus (cornerA) == MorpherProcessor::SlotStatus::loaded);
            expectWithinAbsoluteError (settle (p), 0.5f, 1.0e-5f);
            expect (p.getNotice().text.isEmpty(), "Undo clears its message");
        }

        beginTest ("Replacing can be undone; loading into an empty corner says nothing");
        {
            MorpherProcessor p;
            prepare (p);
            const auto d = testPlugin (p);

            loadTest (p, cornerA, 0.5f, 0);
            expect (p.loadWithUndo (cornerB, d).isEmpty());
            expect (p.getNotice().text.isEmpty());

            expect (p.loadWithUndo (cornerA, d).isEmpty());     // a fresh one, gain 1
            expectEquals (p.getNotice().actionName, juce::String ("Undo"));
            expect (p.getNotice().text.startsWith ("Replaced"), p.getNotice().text);
            expectWithinAbsoluteError (settle (p), 1.0f, 1.0e-5f);

            p.runNoticeAction();
            expectWithinAbsoluteError (settle (p), 0.5f, 1.0e-5f);
        }

        beginTest ("A file that isn't a plug-in is refused in plain words");
        {
            MorpherProcessor p;
            const auto notAPlugin = juce::File::createTempFile (".vst3");
            notAPlugin.replaceWithText ("hello");
            expect (p.findPluginsIn (notAPlugin).isEmpty());
            notAPlugin.deleteFile();

            juce::PluginDescription bogus;
            bogus.name = "Bogus";
            bogus.pluginFormatName = "VST3";
            bogus.fileOrIdentifier = "/nowhere/Bogus.vst3";
            const auto error = p.loadWithUndo (cornerA, bogus);
            expect (error.startsWith ("Couldn't open Bogus."), error);
            expect (p.getStatus (cornerA) == MorpherProcessor::SlotStatus::empty, "a failed choice leaves the corner as it was");
            expect (p.getNotice().isWarning);
        }

        beginTest ("The host can automate the pad as Morph X and Morph Y");
        {
            MorpherProcessor p;
            expectEquals (p.getXParameter().getName (64), juce::String ("Morph X"));
            expectEquals (p.getYParameter().getName (64), juce::String ("Morph Y"));
            expectEquals (p.getXParameter().getText (0.25f, 16), juce::String ("25%"));
            expect (p.getXParameter().isAutomatable());
        }

        beginTest ("Bypass on and off while playing: no gap, nothing old, no click");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 2000);
            run (p, 1.0f, 60);

            const auto on = run (p, 1.0f, 40, true);
            expect (lowest (on) > 0.499f, "bypassing left a gap");
            expectWithinAbsoluteError (on.back(), 1.0f, 1.0e-5f);
            expect (biggestStep (on) < 0.01f, "bypassing clicked");

            const auto off = run (p, 1.0f, 40);
            expect (lowest (off) > 0.499f && highest (off) < 1.001f, "the way back left a gap");
            expect (biggestStep (off) < 0.01f, "the way back clicked");

            // A different sound while bypassed: coming back mustn't replay the one before.
            run (p, 0.8f, 60);
            run (p, 0.2f, 60, true);
            expect (highest (run (p, 0.2f, 40)) < 0.201f, "the sound from before the bypass came back");
            run (p, 0.8f, 60);
            run (p, 0.2f, 60);
            expect (highest (run (p, 0.2f, 40, true)) < 0.201f, "an old sound came out of the bypass");
        }

        beginTest ("Swapping plug-ins while playing: never a gap or the unprocessed sound");
        {
            // A copy elsewhere, so it counts as a different plug-in.
            const auto folder = juce::File::createTempFile ("morpher-test");
            const auto copy = folder.getChildFile ("Other.vst3");
            const juce::File original (MORPHER_TEST_PLUGIN);
            folder.createDirectory();
            expect (original.isDirectory() ? original.copyDirectoryTo (copy) : original.copyFileTo (copy));

            {
                MorpherProcessor p;
                prepare (p);
                loadTest (p, cornerA, 0.5f, 0);
                loadTest (p, cornerB, 0.5f, 2000);      // so A is held back by 2000

                const auto first = testPlugin (p);
                const auto others = p.findPluginsIn (copy);
                expectEquals (others.size(), 1);
                const auto state = p.capture (cornerA).state;
                run (p, 1.0f, 60);

                std::atomic<bool> stop { false };
                std::vector<float> heard;
                std::thread audio ([&]
                {
                    while (! stop)
                    {
                        const auto out = run (p, 1.0f, 1);
                        heard.insert (heard.end(), out.begin(), out.end());
                        std::this_thread::sleep_for (std::chrono::microseconds (100));
                    }
                });

                for (int i = 0; i < 30 && ! others.isEmpty(); ++i)
                {
                    p.load (cornerA, i % 2 == 0 ? *others[0] : first, &state);
                    juce::Thread::sleep (5);
                }

                stop = true;
                audio.join();

                // A block that lands on the very instant of a swap may dip, but only smoothly.
                expect (highest (heard) < 0.51f, "the unprocessed sound got out: " + juce::String (highest (heard)));
                expect (biggestStep (heard) < 0.01f, "a swap clicked: " + juce::String (biggestStep (heard)));

                int silent = 0;
                for (auto v : heard)
                    silent += std::abs (v) < 1.0e-4f;
                expect (silent < 1000, "swaps left gaps: " + juce::String (silent) + " silent samples");
            }

            folder.deleteRecursively();
        }

        beginTest ("A plug-in changing its latency while playing doesn't click");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerB, 1.0f, 500);
            moveTo (p, 0.0f, 1.0f);
            juce::AudioBuffer<float> buffer (2, block);
            juce::MidiBuffer midi;
            std::vector<float> out;
            int n = 0;

            for (int b = 0; b < 120; ++b)
            {
                if (b == 60)
                    for (auto* param : p.getInstance (cornerB)->getParameters())
                        if (param->getName (32) == "Latency")
                        {
                            param->setValueNotifyingHost (900.0f / 4000.0f);
                            pump();
                        }

                for (int i = 0; i < block; ++i, ++n)
                    for (int ch = 0; ch < 2; ++ch)
                        buffer.setSample (ch, i, (float) std::sin (n * juce::MathConstants<double>::twoPi * 100.0 / rate));

                p.processBlock (buffer, midi);
                if (b >= 20)
                    out.insert (out.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + block);
            }

            expectEquals (p.getLatencySamples(), 900);
            expect (biggestStep (out) < 0.03f, juce::String (biggestStep (out)));     // the sine itself steps 0.013
        }

        beginTest ("A project reopened off the message thread is silent until it's ready, never wrong");
        {
            juce::MemoryBlock saved;

            {
                MorpherProcessor p;
                prepare (p);
                loadTest (p, cornerA, 0.5f, 0);
                p.getStateInformation (saved);
            }

            {
                MorpherProcessor p;
                prepare (p);
                std::thread ([&] { p.setStateInformation (saved.getData(), (int) saved.getSize()); }).join();
                expectEquals (highest (run (p, 1.0f, 10)), 0.0f, "the unprocessed sound got out");

                juce::MemoryBlock again;
                p.getStateInformation (again);
                expect (again == saved, "saved before it's ready, it's saved as it was");

                pump();
                expectWithinAbsoluteError (settle (p), 0.5f, 1.0e-5f);
            }

            {
                // Rendering offline from another thread, right after: it waits.
                MorpherProcessor p;
                p.setNonRealtime (true);
                prepare (p);
                std::vector<float> out;
                std::atomic<bool> done { false };
                std::thread render ([&]
                {
                    p.setStateInformation (saved.getData(), (int) saved.getSize());
                    out = run (p, 1.0f, 10);
                    done = true;
                });

                while (! done)
                    pump();

                render.join();
                expectWithinAbsoluteError (out.front(), 0.5f, 1.0e-5f, "from the first sample");
                expectWithinAbsoluteError (lowest (out), 0.5f, 1.0e-5f);
                expectWithinAbsoluteError (highest (out), 0.5f, 1.0e-5f);
            }
        }

        beginTest ("Saving and preparing on another thread while plug-ins load doesn't lock up");
        {
            // On the heap and never freed if it does lock up, so that fails rather than hangs.
            struct Shared { MorpherProcessor p; std::atomic<bool> stop { false }; std::atomic<int> saves { 0 }; };
            auto shared = std::make_shared<Shared>();
            prepare (shared->p);
            const auto d = testPlugin (shared->p);
            shared->p.load (cornerA, d);

            std::atomic<bool> finished { false };
            std::thread watchdog ([&]
            {
                for (int i = 0; i < 300 && ! finished; ++i)
                    std::this_thread::sleep_for (std::chrono::milliseconds (100));

                if (! finished)
                {
                    std::fputs ("FAILED: saving while loading locked up\n", stdout);
                    std::fflush (stdout);
                    std::_Exit (1);
                }
            });

            std::atomic<bool> stopped { false };
            std::thread saver ([shared, &stopped]
            {
                while (! shared->stop)
                {
                    juce::MemoryBlock m;
                    shared->p.getStateInformation (m);

                    if (++shared->saves % 5 == 0)
                        shared->p.prepareToPlay (rate, block);
                }

                stopped = true;
            });

            for (int i = 0; i < 40; ++i)
            {
                shared->p.remove (cornerB);
                shared->p.load (cornerB, d);
                juce::MessageManager::getInstance()->runDispatchLoopUntil (5);
            }

            shared->stop = true;

            while (! stopped)
                pump();

            saver.join();
            finished = true;
            watchdog.join();
            expect (shared->saves > 0);
        }

        beginTest ("Undo goes when its corner, or the whole project, changes some other way");
        {
            MorpherProcessor p;
            prepare (p);
            const auto d = testPlugin (p);
            juce::MemoryBlock emptyProject;
            p.getStateInformation (emptyProject);

            p.load (cornerA, d);
            p.removeWithUndo (cornerA);
            p.loadWithUndo (cornerB, d);
            expectEquals (p.getNotice().actionName, juce::String ("Undo"), "another corner leaves it alone");
            p.loadWithUndo (cornerA, d);
            expect (p.getNotice().text.isEmpty(), "Undo would have replaced the new plug-in");

            p.removeWithUndo (cornerA);
            p.setStateInformation (emptyProject.getData(), (int) emptyProject.getSize());
            expect (p.getNotice().text.isEmpty(), "Undo would have put it in another project");
        }

        beginTest ("Each corner has its own gain, smoothed, saved, and 0 dB in older projects");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.5f, 0);
            juce::MemoryBlock older;
            p.getStateInformation (older);
            auto xml = juce::AudioProcessor::getXmlFromBinary (older.getData(), (int) older.getSize());
            auto* params = xml->getChildByName ("PARAMETERS");
            expect (params != nullptr);

            for (int s = 0; s < numSlots; ++s)
                if (auto* child = params->getChildByAttribute ("id", juce::String ("gain") + cornerName (s)))
                    params->removeChildElement (child, true);

            juce::AudioProcessor::copyXmlToBinary (*xml, older);

            run (p, 1.0f, 20);
            setGain (p, cornerA, 6.0f);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "a change of gain clicked");
            expectWithinAbsoluteError (settle (p), 0.5f * juce::Decibels::decibelsToGain (6.0f), 1.0e-4f);

            moveTo (p, 1.0f, 1.0f);
            expectWithinAbsoluteError (settle (p), 1.0f, 1.0e-5f, "B is untouched");
            setGain (p, cornerB, -12.0f);
            expectWithinAbsoluteError (settle (p), juce::Decibels::decibelsToGain (-12.0f), 1.0e-4f, "an empty corner has one too");
            expectWithinAbsoluteError (run (p, 1.0f, 20, true).back(), 1.0f, 1.0e-5f, "bypassed, it's not heard");

            juce::MemoryBlock saved;
            p.getStateInformation (saved);
            MorpherProcessor q;
            q.setStateInformation (saved.getData(), (int) saved.getSize());
            expectEquals (q.getGainParameter (cornerA).getCurrentValueAsText(), juce::String ("+6.0 dB"));
            expectEquals (q.getGainParameter (cornerB).getCurrentValueAsText(), juce::String ("-12.0 dB"));

            q.setStateInformation (older.getData(), (int) older.getSize());
            expectEquals (q.getGainParameter (cornerA).getCurrentValueAsText(), juce::String ("0.0 dB"));
            expect (q.getGainParameter (cornerA).isAutomatable());
            expectEquals (q.getGainParameter (cornerD).getName (64), juce::String ("Gain D"));
        }

        auto set = [] (juce::RangedAudioParameter& param, bool on) { param.setValueNotifyingHost (on ? 1.0f : 0.0f); };

        beginTest ("Mute and Solo: what's heard, smoothed, over an empty corner too, and not while bypassed");
        {
            MorpherProcessor p;
            prepare (p);
            loadTest (p, cornerA, 0.8f, 0);
            loadTest (p, cornerB, 0.4f, 0);
            moveTo (p, 0.5f, 0.5f);         // a quarter of each; C and D pass the 1 through
            expectWithinAbsoluteError (settle (p), 0.8f, 1.0e-4f);

            set (p.getMuteParameter (cornerC), true);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "muting clicked");
            expectWithinAbsoluteError (settle (p), 0.55f, 1.0e-4f, "C is out, the others unchanged");

            set (p.getSoloParameter (cornerB), true);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "soloing clicked");
            expectWithinAbsoluteError (settle (p), 0.4f, 1.0e-4f, "only B, in full");
            moveTo (p, 0.0f, 0.0f);
            const auto moving = run (p, 1.0f, 20);
            expectWithinAbsoluteError (lowest (moving), 0.4f, 1.0e-4f, "the pad doesn't change it");
            expectWithinAbsoluteError (highest (moving), 0.4f, 1.0e-4f, "the pad doesn't change it");
            setGain (p, cornerB, 6.0f);
            expectWithinAbsoluteError (settle (p), 0.4f * juce::Decibels::decibelsToGain (6.0f), 1.0e-3f, "its gain does");
            setGain (p, cornerB, 0.0f);
            settle (p);
            set (p.getSoloParameter (cornerA), true);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "soloing a second clicked");
            expectWithinAbsoluteError (settle (p), 0.6f, 1.0e-4f, "A and B, half each");
            set (p.getMixParameter(), true);
            expectWithinAbsoluteError (settle (p), 1.2f * std::sqrt (0.5f), 1.0e-4f, "by power, when the mix is");
            set (p.getMixParameter(), false);
            settle (p);
            set (p.getMuteParameter (cornerA), true);
            expectWithinAbsoluteError (settle (p), 0.4f, 1.0e-4f, "Mute beats Solo, and B has it all again");
            set (p.getMuteParameter (cornerB), true);
            expectEquals (settle (p), 0.0f, "silent, not just quiet");
            expectWithinAbsoluteError (run (p, 1.0f, 20, true).back(), 1.0f, 1.0e-5f, "bypassed, all is heard");

            for (int s = 0; s < numSlots; ++s)
            {
                set (p.getMuteParameter (s), false);
                set (p.getSoloParameter (s), false);
            }

            moveTo (p, 0.5f, 0.5f);
            expectWithinAbsoluteError (settle (p), 0.8f, 1.0e-4f, "all back");

            // Soloing the corner you're already at changes nothing, on or off.
            moveTo (p, 0.0f, 1.0f);
            settle (p);

            for (auto on : { true, false, true })
            {
                set (p.getSoloParameter (cornerA), on);
                const auto same = run (p, 1.0f, 20);
                expectWithinAbsoluteError (lowest (same), 0.8f, 1.0e-4f, "dipped");
                expectWithinAbsoluteError (highest (same), 0.8f, 1.0e-4f, "swelled");
            }
        }

        beginTest ("Equal power: chosen from the mix, joined smoothly, and no click leaving a corner");
        {
            MorpherProcessor p;
            prepare (p);
            moveTo (p, 0.5f, 0.5f);
            expectWithinAbsoluteError (settle (p), 1.0f, 1.0e-5f, "linear to start with");
            set (p.getMixParameter(), true);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "changing the mix clicked");
            expectWithinAbsoluteError (settle (p), 2.0f, 1.0e-4f, "four of the same are 6 dB up in the middle");

            for (int s = 0; s < numSlots; ++s)
            {
                const auto corner = cornerPosition (s);
                moveTo (p, corner[0], corner[1]);
                expectWithinAbsoluteError (settle (p), 1.0f, 1.0e-5f, "each corner is as loud as before");
            }

            // Leaving A for B at once, with only B heard: the steepest start there is.
            moveTo (p, 0.0f, 1.0f);
            for (auto s : { cornerA, cornerC, cornerD })
                set (p.getMuteParameter (s), true);
            expectEquals (settle (p), 0.0f);
            moveTo (p, 1.0f, 1.0f);
            expect (biggestStep (run (p, 1.0f, 20)) < 0.01f, "leaving a corner clicked");
        }

        beginTest ("Mute, Solo and the mix are saved, and off in older projects");
        {
            MorpherProcessor p;
            juce::MemoryBlock older, saved;
            p.getStateInformation (older);
            auto xml = juce::AudioProcessor::getXmlFromBinary (older.getData(), (int) older.getSize());
            auto* params = xml->getChildByName ("PARAMETERS");
            juce::StringArray added { "mix" };

            for (int s = 0; s < numSlots; ++s)
            {
                added.add (juce::String ("mute") + cornerName (s));
                added.add (juce::String ("solo") + cornerName (s));
            }

            for (const auto& id : added)
            {
                auto* child = params->getChildByAttribute ("id", id);
                expect (child != nullptr, id);

                if (child != nullptr)
                    params->removeChildElement (child, true);
            }

            juce::AudioProcessor::copyXmlToBinary (*xml, older);

            set (p.getMuteParameter (cornerA), true);
            set (p.getSoloParameter (cornerD), true);
            set (p.getMixParameter(), true);
            p.getStateInformation (saved);

            MorpherProcessor q;
            q.setStateInformation (saved.getData(), (int) saved.getSize());
            expect (q.getSilences() == std::array<Silence, numSlots> { Silence::muted, Silence::notSoloed, Silence::notSoloed, Silence::none });
            expect (q.isEqualPower());

            q.setStateInformation (older.getData(), (int) older.getSize());
            expect (q.getSilences() == std::array<Silence, numSlots> {});
            expect (! q.isEqualPower());

            expectEquals (q.getMuteParameter (cornerB).getName (64), juce::String ("Mute B"));
            expectEquals (q.getSoloParameter (cornerC).getName (64), juce::String ("Solo C"));
            expectEquals (q.getMixParameter().getText (1.0f, 64), juce::String ("Equal Power"));
        }
    }
};

static ProcessorTests processorTests;
