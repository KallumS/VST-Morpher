#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

namespace morpher
{
    /** Hides a jump in a sound. Where one sound gives way to another, the
        difference between the last sample and the next is added back and
        faded to nothing, so the join is smooth and nothing is held up for it.
        Audio thread, except prepare().
    */
    class Join
    {
    public:
        void prepare (int numChannels, int fadeSamples);

        /** Forgets what came before: the next block starts as it is. */
        void reset() noexcept;

        /** The next block doesn't follow on from the last one: smooth it. */
        void start() noexcept     { wanted = true; }

        void process (juce::AudioBuffer<float>& buffer, int start, int num) noexcept;

    private:
        std::vector<float> last, offset;
        int length = 1, position = 1;
        bool wanted = false, fresh = true;
    };

    /** A fixed-size delay, one per corner, that lines each corner up with the
        slowest one (decision 0005). Allocated in prepare(); never allocates
        while processing. A change of delay is smoothed.
    */
    class DelayLine
    {
    public:
        void prepare (int numChannels, int capacitySamples, int fadeSamples);
        /** Silences what's held, without touching the memory: safe on the audio thread. */
        void reset() noexcept;
        int  getCapacity() const noexcept { return capacity; }

        /** Delays the first numChannels of the buffer in place, from start for num samples. */
        void process (juce::AudioBuffer<float>& buffer, int start, int num, int delaySamples) noexcept;

    private:
        juce::AudioBuffer<float> store;
        Join join;
        int capacity = 0, writePos = 0;
        int held = 0;           // samples written since the reset; older ones read as silence
        int lastDelay = -1;     // -1 after a reset
    };

    /** How long a join between two sounds takes. */
    inline constexpr double joinSeconds = 0.02;

    /** Room for the MIDI in a block, so that ordinary and very busy blocks
        alike never allocate on the audio thread. */
    inline constexpr size_t midiBytes = 1 << 16;

    /** One corner of the pad: the plug-in in it, if any, and what it needs to
        run on the audio thread.

        Threads: only the message thread changes which plug-in is here, and
        only while holding the swap lock briefly. The audio thread only ever
        try-locks it, and if it can't (at that instant the two are changing
        places) the corner fades toward silence for that block rather than
        waiting or letting the unprocessed sound out. Rendering offline, it waits.
    */
    class Slot
    {
    public:
        Slot() = default;

        //==========================================================================
        // Message thread.

        /** Allocates for a sample rate, block size and channel count, and
            prepares the plug-in here, if any, for them. Audio must not be
            running. */
        void prepare (double sampleRate, int maxBlockSize, int numChannels, bool nonRealtime);
        void release();

        /** Puts a plug-in here (or none) and hands back the one that was, for
            discard(). The new one is prepared first, if audio is prepared. */
        std::unique_ptr<juce::AudioPluginInstance> swap (std::unique_ptr<juce::AudioPluginInstance>);

        /** Lets go of a plug-in swap() handed back. It can take a while, so
            line the corners up again first. */
        void discard (std::unique_ptr<juce::AudioPluginInstance>) const;

        juce::AudioPluginInstance* getInstance() const noexcept   { return instance.get(); }
        int  getPluginLatency() const;

        /** How long to hold this corner back so it lines up with the slowest. */
        void setDelay (int samples) noexcept      { delaySamples.store (samples); }
        int  getDelay() const noexcept            { return delaySamples.load(); }
        int  getDelayCapacity() const noexcept    { return delay.getCapacity(); }

        void setNonRealtime (bool) noexcept;
        void reset();

        //==========================================================================
        // Audio thread.

        /** Runs this corner over num samples of dry, from start, and writes
            its delayed output to out, from 0. An empty corner passes dry
            through (decision 0004). */
        void process (const juce::AudioBuffer<float>& dry, int start, int num, int numChannels,
                      const juce::MidiBuffer& midi, juce::AudioPlayHead* playHead,
                      juce::AudioBuffer<float>& out) noexcept;

        /** Prepares an instance to run with Morpher's layout. */
        static void configure (juce::AudioPluginInstance&, int numChannels,
                               double sampleRate, int maxBlockSize, bool nonRealtime);

    private:
        void allocateWork();

        juce::SpinLock swapLock;
        std::unique_ptr<juce::AudioPluginInstance> instance;
        juce::AudioBuffer<float> work;
        juce::MidiBuffer midiCopy;
        bool swapped = false;                       // guarded by swapLock
        std::atomic<bool> resetWanted { false };

        // Audio thread.
        bool missedSwap = false;                    // the last block couldn't get the lock
        Join join;
        DelayLine delay;

        std::atomic<int> delaySamples { 0 };

        double sampleRate = 0.0;
        int maxBlock = 0, channels = 2;
        bool prepared = false;
        std::atomic<bool> nonRealtime { false };

        JUCE_DECLARE_NON_COPYABLE (Slot)
    };
}
