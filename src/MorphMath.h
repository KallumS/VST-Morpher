#pragma once

#include <array>
#include <cmath>

namespace morpher
{
    inline constexpr int numSlots = 4;

    /** The four corners of the pad, in reading order. */
    enum Corner { cornerA = 0, cornerB = 1, cornerC = 2, cornerD = 3 };

    inline const char* cornerName (int slot)
    {
        static constexpr const char* names[] { "A", "B", "C", "D" };
        return (slot >= 0 && slot < numSlots) ? names[slot] : "?";
    }

    /** How much of each corner is heard at a point on the pad.

        x runs 0 (left) to 1 (right) and y runs 0 (bottom) to 1 (top), so
        A is top left, B top right, C bottom left and D bottom right.

        The weights are bilinear and always add up to 1: the sounds are mixed
        at their own level, which keeps a level steady when the corners sound
        alike - and plug-ins fed the same input usually do (decision 0003).
    */
    inline std::array<float, numSlots> weightsAt (float x, float y) noexcept
    {
        x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
        y = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);

        return { (1.0f - x) * y,             // A, top left
                 x * y,                      // B, top right
                 (1.0f - x) * (1.0f - y),    // C, bottom left
                 x * (1.0f - y) };           // D, bottom right
    }

    /** The same point mixed at equal power: the squares add up to 1, not the
        weights, which keeps the loudness steady when the corners sound
        nothing alike (decision 0018).

        Each direction follows a quarter of a sine. The square root of the
        weights above would also do, but it leaves a corner infinitely
        steeply, so a quick move away from one would click.
    */
    inline std::array<float, numSlots> equalPowerWeightsAt (float x, float y) noexcept
    {
        x = x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
        y = y < 0.0f ? 0.0f : (y > 1.0f ? 1.0f : y);

        // Exactly 0 at the far edge, where a cosine would leave a trace.
        constexpr float quarter = 1.57079632679f;
        const auto right = std::sin (x * quarter), left   = std::sin ((1.0f - x) * quarter);
        const auto top   = std::sin (y * quarter), bottom = std::sin ((1.0f - y) * quarter);

        return { left * top, right * top, left * bottom, right * bottom };
    }

    /** Between the two: 0 is weightsAt, 1 is equalPowerWeightsAt. */
    inline std::array<float, numSlots> mixWeightsAt (float x, float y, float equalPower) noexcept
    {
        auto w = weightsAt (x, y);

        if (equalPower > 0.0f)
        {
            const auto e = equalPowerWeightsAt (x, y);

            for (size_t s = 0; s < w.size(); ++s)
                w[s] = equalPower < 1.0f ? w[s] + (e[s] - w[s]) * equalPower : e[s];
        }

        return w;
    }

    inline bool anySoloed (const std::array<bool, numSlots>& solo) noexcept
    {
        return solo[0] || solo[1] || solo[2] || solo[3];
    }

    /** Why a corner can't be heard, wherever the pad is. */
    enum class Silence { none, muted, notSoloed };

    /** As on a mixer: with any corner soloed only soloed ones are heard, and
        Mute always silences its own (decision 0017). */
    inline std::array<Silence, numSlots> silences (const std::array<bool, numSlots>& mute,
                                                   const std::array<bool, numSlots>& solo) noexcept
    {
        const auto anySolo = anySoloed (solo);
        std::array<Silence, numSlots> result {};

        for (size_t s = 0; s < result.size(); ++s)
            result[s] = mute[s] ? Silence::muted : (anySolo && ! solo[s] ? Silence::notSoloed : Silence::none);

        return result;
    }

    /** While any corner is soloed, these replace the pad's weights: a corner
        soloed alone is heard in full, and several share the level evenly, by
        weight or by power to match the mix (decision 0017). */
    inline std::array<float, numSlots> soloWeights (const std::array<bool, numSlots>& mute,
                                                    const std::array<bool, numSlots>& solo, bool equalPower) noexcept
    {
        int heard = 0;

        for (size_t s = 0; s < numSlots; ++s)
            heard += solo[s] && ! mute[s] ? 1 : 0;

        const auto each = heard == 0 ? 0.0f : (equalPower ? std::sqrt (1.0f / (float) heard) : 1.0f / (float) heard);
        std::array<float, numSlots> w {};

        for (size_t s = 0; s < numSlots; ++s)
            w[s] = solo[s] && ! mute[s] ? each : 0.0f;

        return w;
    }

    /** Where each corner sits, as an (x, y) pair. */
    inline std::array<float, 2> cornerPosition (int slot) noexcept
    {
        switch (slot)
        {
            case cornerA: return { 0.0f, 1.0f };
            case cornerB: return { 1.0f, 1.0f };
            case cornerC: return { 0.0f, 0.0f };
            default:      return { 1.0f, 0.0f };
        }
    }
}
