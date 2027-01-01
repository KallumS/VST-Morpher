#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include "HouseLookAndFeel.h"
#include "../MorphMath.h"

namespace morpher
{
    /** One corner's panel: what's in it, how much of it is heard, its
        gain, Mute and Solo, and its buttons. Buttons that would do nothing
        aren't shown (an empty corner has no Edit or Remove), rather than
        shown dimmed.
    */
    class SlotPanel final : public juce::Component
    {
    public:
        SlotPanel (int slotIndex, juce::RangedAudioParameter& gain,
                   juce::RangedAudioParameter& mute, juce::RangedAudioParameter& solo);

        struct State
        {
            enum class Kind { empty, loaded, missing } kind = Kind::empty;
            juce::String name, detail;
            float level = 0.0f;           // 0 to 1
            Silence silence = Silence::none;
            bool windowOpen = false;
            bool hasEditor = false;
        };

        void setState (const State&);

        /** A corner's share in words: "46%", or why it can't be heard. */
        static juce::String describeLevel (float level, Silence);
        const State& getState() const noexcept   { return state; }

        /** The height this panel needs at a width, buttons wrapped. */
        int getIdealHeight (int width) const;

        void paint (juce::Graphics&) override;
        void resized() override;

        std::function<void()> onChoose, onEdit, onRemove;

        HouseButton muteButton, soloButton, chooseButton, editButton, removeButton;
        HouseSlider gainSlider;

        const int slot;

    private:
        juce::Array<HouseButton*> visibleButtons() const;
        int layoutButtons (juce::Rectangle<int> area, bool apply);
        juce::Rectangle<int> buttonArea (int width, int height) const;
        juce::Rectangle<int> gainRow (int width) const;
        int textHeight (int width) const;

        State state;
        juce::SliderParameterAttachment gainAttachment;
        juce::ButtonParameterAttachment muteAttachment, soloAttachment;

        JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (SlotPanel)
    };
}
