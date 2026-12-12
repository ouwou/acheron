/*
 * Ported from WebRTC's modules/audio_processing/agc2 (gain_controller2, adaptive_digital_gain_controller,
 * speech_level_estimator_impl, saturation_protector, noise_level_estimator, gain_applier, limiter,
 * fixed_digital_level_estimator, interpolated_gain_curve).
 *
 * Copyright (c) 2011, The WebRTC project authors. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met:
 *
 *   * Redistributions of source code must retain the above copyright
 *     notice, this list of conditions and the following disclaimer.
 *
 *   * Redistributions in binary form must reproduce the above copyright
 *     notice, this list of conditions and the following disclaimer in
 *     the documentation and/or other materials provided with the
 *     distribution.
 *
 *   * Neither the name of Google nor the names of its contributors may
 *     be used to endorse or promote products derived from this software
 *     without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

#include "AutomaticGainControl.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace Acheron {
namespace Core {
namespace Audio {

namespace {

// the official client's automaticGainControlConfig, which discord_voice.node hands to webrtc as is
constexpr float HEADROOM_DB = 5.0f;
constexpr float MAX_GAIN_DB = 50.0f;
constexpr float INITIAL_GAIN_DB = 15.0f;
constexpr float MAX_GAIN_CHANGE_DB_PER_SECOND = 6.0f;
constexpr float MAX_OUTPUT_NOISE_LEVEL_DBFS = -50.0f;

constexpr int BLOCK_MS = 10;
constexpr float MIN_LEVEL_DBFS = -90.30899869919436f;
constexpr float MAX_ABS_SAMPLE = 32768.0f;
constexpr float VAD_CONFIDENCE = 0.95f;
constexpr int ADJACENT_SPEECH_BLOCKS = 12;
constexpr int MS_TO_CONFIDENCE = 400;
constexpr float LEVEL_LEAK = 1.0f - 1.0f / MS_TO_CONFIDENCE;
constexpr float INITIAL_HEADROOM_DB = 20.0f;
constexpr int PEAK_PERIOD_MS = 400;
constexpr float MIN_HEADROOM_DB = 12.0f;
constexpr float MAX_HEADROOM_DB = 25.0f;
constexpr float HEADROOM_ATTACK = 0.9988493699365052f;
constexpr float HEADROOM_DECAY = 0.9997697679981565f;
constexpr float LIMITER_THRESHOLD_FOR_GAIN_DBFS = -1.0f;
constexpr float MAX_GAIN_CHANGE_DB_PER_BLOCK = MAX_GAIN_CHANGE_DB_PER_SECOND * BLOCK_MS / 1000.0f;
constexpr int NOISE_PERIOD_BLOCKS = 500;
constexpr float NOISE_ATTACK = 0.5f;
// -84 dBFS
constexpr float MIN_NOISE_ENERGY = 48000 * 2.0f * 2.0f / 100;
constexpr int LIMITER_SUB_BLOCKS = 20;
constexpr int LIMITER_SUB_BLOCK_SAMPLES = AutomaticGainControl::BLOCK_SAMPLES / LIMITER_SUB_BLOCKS;
constexpr float LIMITER_DECAY = 0.9971259f;
constexpr float LIMITER_FIRST_ATTACK_POWER = 8.0f;
constexpr float LIMITER_SATURATION_LEVEL = 36766.300710566735f;

constexpr std::array<float, 32> LIMITER_CURVE_LEVELS = {
    30057.296875f, 30148.986328125f, 30240.67578125f, 30424.052734375f, 30607.4296875f, 30790.806640625f, 30974.18359375f, 31157.560546875f,
    31340.939453125f, 31524.31640625f, 31707.693359375f, 31891.0703125f, 32074.447265625f, 32257.82421875f, 32441.201171875f, 32624.580078125f,
    32807.95703125f, 32991.33203125f, 33174.7109375f, 33358.08984375f, 33541.46484375f, 33724.84375f, 33819.53515625f, 34009.5390625f,
    34200.05859375f, 34389.81640625f, 34674.48828125f, 35054.375f, 35434.86328125f, 35814.81640625f, 36195.16796875f, 36575.03125f
};
constexpr std::array<float, 32> LIMITER_CURVE_SLOPES = {
    -3.515235675877192989e-07f, -1.050251626111275982e-06f, -2.085213736791047268e-06f, -3.443004743530764244e-06f,
    -4.773849468620028347e-06f, -6.077375928725814447e-06f, -7.353257842623861507e-06f, -8.601219633419532329e-06f,
    -9.821013009059242904e-06f, -1.101243378798244521e-05f, -1.217532644659513608e-05f, -1.330956911260727793e-05f,
    -1.441507538402220234e-05f, -1.549179251014720649e-05f, -1.653970684856176376e-05f, -1.755882840370759368e-05f,
    -1.854918446042574942e-05f, -1.951086778717581183e-05f, -2.044398024736437947e-05f, -2.1348627342376858e-05f,
    -2.222496914328075945e-05f, -2.265374678245279938e-05f, -2.242570917587727308e-05f, -2.220122041762806475e-05f,
    -2.19802095671184361e-05f, -2.176260204578284174e-05f, -2.133731686626560986e-05f, -2.092481918225530535e-05f,
    -2.052459603874012828e-05f, -2.013615448959171772e-05f, -1.975903069251216948e-05f, -1.939277899509761482e-05f
};
constexpr std::array<float, 32> LIMITER_CURVE_OFFSETS = {
    1.010565876960754395f, 1.031631827354431152f, 1.062929749488830566f, 1.104239225387573242f, 1.144973039627075195f, 1.185109615325927734f,
    1.224629044532775879f, 1.263512492179870605f, 1.301741957664489746f, 1.339300632476806641f, 1.376173257827758789f, 1.412345528602600098f,
    1.447803974151611328f, 1.482536554336547852f, 1.516532182693481445f, 1.549780607223510742f, 1.582272171974182129f, 1.613999366760253906f,
    1.644955039024353027f, 1.675132393836975098f, 1.704526185989379883f, 1.718986630439758301f, 1.711274504661560059f, 1.703639745712280273f,
    1.696081161499023438f, 1.688597679138183594f, 1.673851132392883301f, 1.659391283988952637f, 1.645209431648254395f, 1.631297469139099121f,
    1.617647409439086914f, 1.604251742362976074f
};

[[nodiscard]] float dbfsOf(float level)
{
    return level <= 1.0f ? MIN_LEVEL_DBFS : 20.0f * std::log10(level) + MIN_LEVEL_DBFS;
}

[[nodiscard]] float energyDbfs(float energy)
{
    const float meanSquare = energy / AutomaticGainControl::BLOCK_SAMPLES;
    return meanSquare <= 1.0f ? MIN_LEVEL_DBFS : 10.0f * std::log10(meanSquare) + MIN_LEVEL_DBFS;
}

[[nodiscard]] float ratioOf(float db)
{
    return std::pow(10.0f, db / 20.0f);
}

[[nodiscard]] float limiterGainFor(float level)
{
    if (level <= LIMITER_CURVE_LEVELS.front())
        return 1.0f;
    if (level >= LIMITER_SATURATION_LEVEL)
        return MAX_ABS_SAMPLE / level;
    const auto piece = std::distance(LIMITER_CURVE_LEVELS.begin(), std::lower_bound(LIMITER_CURVE_LEVELS.begin(), LIMITER_CURVE_LEVELS.end(), level)) - 1;
    return LIMITER_CURVE_SLOPES[piece] * level + LIMITER_CURVE_OFFSETS[piece];
}

} // namespace

void AutomaticGainControl::SpeechLevelEstimator::reset()
{
    // the level the initial gain is right for
    const float initialLevelDbfs = std::clamp(-INITIAL_HEADROOM_DB - INITIAL_GAIN_DB - HEADROOM_DB, -90.0f, 30.0f);
    preliminary = { MS_TO_CONFIDENCE, initialLevelDbfs, 1.0f };
    reliable = preliminary;
    levelDbfs = initialLevelDbfs;
    confident = false;
    adjacentSpeechBlocks = 0;
}

void AutomaticGainControl::SpeechLevelEstimator::update(float rmsDbfs, float speechProbability)
{
    if (speechProbability < VAD_CONFIDENCE) {
        // a short burst of speech doesn't count
        if (adjacentSpeechBlocks >= ADJACENT_SPEECH_BLOCKS)
            reliable = preliminary;
        else if (adjacentSpeechBlocks > 0)
            preliminary = reliable;
        adjacentSpeechBlocks = 0;
    } else {
        adjacentSpeechBlocks++;
        const bool settled = preliminary.msToConfidence == 0;
        if (!settled)
            preliminary.msToConfidence -= BLOCK_MS;
        const float leak = settled ? LEVEL_LEAK : 1.0f;
        preliminary.weightedLevelSum = preliminary.weightedLevelSum * leak + rmsDbfs * speechProbability;
        preliminary.weightSum = preliminary.weightSum * leak + speechProbability;
        if (adjacentSpeechBlocks >= ADJACENT_SPEECH_BLOCKS)
            levelDbfs = std::clamp(preliminary.weightedLevelSum / preliminary.weightSum, -90.0f, 30.0f);
    }
    confident = reliable.msToConfidence == 0 || (adjacentSpeechBlocks >= ADJACENT_SPEECH_BLOCKS && preliminary.msToConfidence == 0);
}

void AutomaticGainControl::SaturationProtector::reset()
{
    preliminary = { INITIAL_HEADROOM_DB, {}, 0, 0, MIN_LEVEL_DBFS, 0 };
    reliable = preliminary;
    headroomDb = INITIAL_HEADROOM_DB;
    adjacentSpeechBlocks = 0;
}

void AutomaticGainControl::SaturationProtector::analyze(float speechProbability, float peakDbfs, float speechLevelDbfs)
{
    if (speechProbability < VAD_CONFIDENCE) {
        if (adjacentSpeechBlocks >= ADJACENT_SPEECH_BLOCKS)
            reliable = preliminary;
        else if (adjacentSpeechBlocks > 0)
            preliminary = reliable;
        adjacentSpeechBlocks = 0;
        return;
    }

    adjacentSpeechBlocks++;
    State &state = preliminary;
    state.maxPeakDbfs = std::max(state.maxPeakDbfs, peakDbfs);
    state.msSincePush += BLOCK_MS;
    if (state.msSincePush > PEAK_PERIOD_MS) {
        state.peaks[state.nextPeak] = state.maxPeakDbfs;
        state.nextPeak = (state.nextPeak + 1) % PEAK_HISTORY;
        state.peakCount = std::min(state.peakCount + 1, PEAK_HISTORY);
        state.maxPeakDbfs = MIN_LEVEL_DBFS;
        state.msSincePush = 0;
    }

    // the oldest peak kept, so the headroom trails the peaks
    const float delayedPeakDbfs = state.peakCount == 0 ? state.maxPeakDbfs : state.peaks[state.peakCount == PEAK_HISTORY ? state.nextPeak : 0];
    const float differenceDb = delayedPeakDbfs - speechLevelDbfs;
    const float smoothing = differenceDb > state.headroomDb ? HEADROOM_ATTACK : HEADROOM_DECAY;
    state.headroomDb = std::clamp(state.headroomDb * smoothing + differenceDb * (1.0f - smoothing), MIN_HEADROOM_DB, MAX_HEADROOM_DB);

    if (adjacentSpeechBlocks >= ADJACENT_SPEECH_BLOCKS)
        headroomDb = state.headroomDb;
}

void AutomaticGainControl::NoiseFloorEstimator::reset()
{
    firstPeriod = true;
    preliminarySet = false;
    preliminaryEnergy = MIN_NOISE_ENERGY;
    energy = MIN_NOISE_ENERGY;
    blocksLeftInPeriod = NOISE_PERIOD_BLOCKS;
}

float AutomaticGainControl::NoiseFloorEstimator::analyze(const Block &block, int channels)
{
    float blockEnergy = 0.0f;
    for (int c = 0; c < channels; c++) {
        float channelEnergy = 0.0f;
        for (float sample : block[c])
            channelEnergy += sample * sample;
        blockEnergy = std::max(blockEnergy, channelEnergy);
    }
    // muted, or too quiet to measure
    if (blockEnergy <= MIN_NOISE_ENERGY)
        return energyDbfs(energy);

    preliminaryEnergy = preliminarySet ? std::min(preliminaryEnergy, blockEnergy) : blockEnergy;
    preliminarySet = true;

    // the quietest block of every 5 s; falls at once, rises slowly
    if (blocksLeftInPeriod == 0) {
        firstPeriod = false;
        energy = energy < preliminaryEnergy ? NOISE_ATTACK * preliminaryEnergy + (1.0f - NOISE_ATTACK) * energy : preliminaryEnergy;
        blocksLeftInPeriod = NOISE_PERIOD_BLOCKS;
        preliminarySet = false;
    } else {
        energy = firstPeriod ? preliminaryEnergy : std::min(energy, preliminaryEnergy);
        blocksLeftInPeriod--;
    }
    return energyDbfs(energy);
}

void AutomaticGainControl::Limiter::reset()
{
    envelope = 0.0f;
    lastScalingFactor = 1.0f;
}

void AutomaticGainControl::Limiter::process(Block &block, int channels)
{
    std::array<float, LIMITER_SUB_BLOCKS> levels = {};
    for (int c = 0; c < channels; c++) {
        for (int sub = 0; sub < LIMITER_SUB_BLOCKS; sub++) {
            for (int i = 0; i < LIMITER_SUB_BLOCK_SAMPLES; i++)
                levels[sub] = std::max(levels[sub], std::abs(block[c][sub * LIMITER_SUB_BLOCK_SAMPLES + i]));
        }
    }
    // a rise shows one step early so the interpolated gain can't miss it
    for (int sub = 0; sub < LIMITER_SUB_BLOCKS - 1; sub++)
        levels[sub] = std::max(levels[sub], levels[sub + 1]);
    for (float &level : levels) {
        if (level <= envelope)
            level = level * (1.0f - LIMITER_DECAY) + envelope * LIMITER_DECAY;
        envelope = level;
    }

    std::array<float, LIMITER_SUB_BLOCKS + 1> factors;
    factors[0] = lastScalingFactor;
    std::transform(levels.begin(), levels.end(), factors.begin() + 1, limiterGainFor);
    lastScalingFactor = factors.back();

    std::array<float, BLOCK_SAMPLES> perSample;
    const bool attack = factors[0] > factors[1];
    for (int sub = 0; sub < LIMITER_SUB_BLOCKS; sub++) {
        const float step = (factors[sub + 1] - factors[sub]) / LIMITER_SUB_BLOCK_SAMPLES;
        for (int i = 0; i < LIMITER_SUB_BLOCK_SAMPLES; i++) {
            float &factor = perSample[sub * LIMITER_SUB_BLOCK_SAMPLES + i];
            if (sub == 0 && attack) {
                // a curve rather than a line, so a sudden rise doesn't overshoot
                const float t = static_cast<float>(i) / LIMITER_SUB_BLOCK_SAMPLES;
                factor = std::pow(1.0f - t, LIMITER_FIRST_ATTACK_POWER) * (factors[0] - factors[1]) + factors[1];
            } else {
                factor = factors[sub] + step * i;
            }
        }
    }

    for (int c = 0; c < channels; c++) {
        for (int i = 0; i < BLOCK_SAMPLES; i++)
            block[c][i] = std::clamp(block[c][i] * perSample[i], -MAX_ABS_SAMPLE, MAX_ABS_SAMPLE - 1.0f);
    }
}

AutomaticGainControl::AutomaticGainControl()
{
    reset();
}

void AutomaticGainControl::reset()
{
    speech.reset();
    saturation.reset();
    noise.reset();
    limiter.reset();
    lastGainDb = INITIAL_GAIN_DB;
    appliedGainFactor = ratioOf(INITIAL_GAIN_DB);
    blocksUntilGainMayRise = ADJACENT_SPEECH_BLOCKS;
}

void AutomaticGainControl::process(int16_t *interleaved, int channels, float speechProbability)
{
    channels = std::clamp(channels, 1, MAX_CHANNELS);
    speechProbability = std::clamp(speechProbability, 0.0f, 1.0f);
    for (int i = 0; i < BLOCK_SAMPLES; i++) {
        for (int c = 0; c < channels; c++)
            block[c][i] = interleaved[i * channels + c];
    }

    // webrtc measures speech on the first channel only
    float peak = 0.0f;
    float energy = 0.0f;
    for (float sample : block[0]) {
        peak = std::max(peak, std::abs(sample));
        energy += sample * sample;
    }
    const float noiseDbfs = noise.analyze(block, channels);
    speech.update(dbfsOf(std::sqrt(energy / BLOCK_SAMPLES)), speechProbability);
    saturation.analyze(speechProbability, dbfsOf(peak), speech.levelDbfs);
    adaptGain(block, channels, speechProbability, noiseDbfs);
    limiter.process(block, channels);

    for (int i = 0; i < BLOCK_SAMPLES; i++) {
        for (int c = 0; c < channels; c++)
            interleaved[i * channels + c] = static_cast<int16_t>(std::lrint(block[c][i]));
    }
}

void AutomaticGainControl::adaptGain(Block &block, int channels, float speechProbability, float noiseDbfs)
{
    // speech peaks to -HEADROOM_DB
    const float inputLevelDbfs = speech.levelDbfs + saturation.headroomDb;
    float targetGainDb = std::clamp(-HEADROOM_DB - inputLevelDbfs, 0.0f, MAX_GAIN_DB);

    targetGainDb = std::min(targetGainDb, std::max(MAX_OUTPUT_NOISE_LEVEL_DBFS - noiseDbfs, 0.0f));

    // until the speech level is known, don't push into the limiter
    const float limiterLevelDbfs = dbfsOf(limiter.envelope);
    if (!speech.confident && limiterLevelDbfs > LIMITER_THRESHOLD_FOR_GAIN_DBFS)
        targetGainDb = std::min(targetGainDb, std::max(LIMITER_THRESHOLD_FOR_GAIN_DBFS - (limiterLevelDbfs - lastGainDb), 0.0f));

    // only rises after a run of speech, and the first rise makes up for the wait
    float maxIncreaseDb = MAX_GAIN_CHANGE_DB_PER_BLOCK;
    if (speechProbability < VAD_CONFIDENCE)
        blocksUntilGainMayRise = ADJACENT_SPEECH_BLOCKS;
    else if (blocksUntilGainMayRise > 0 && --blocksUntilGainMayRise == 0)
        maxIncreaseDb *= ADJACENT_SPEECH_BLOCKS;
    float differenceDb = targetGainDb - lastGainDb;
    if (blocksUntilGainMayRise > 0)
        differenceDb = std::min(differenceDb, 0.0f);
    const float changeDb = std::clamp(differenceDb, -MAX_GAIN_CHANGE_DB_PER_BLOCK, maxIncreaseDb);

    applyGain(block, channels, changeDb != 0.0f ? ratioOf(lastGainDb + changeDb) : appliedGainFactor);
    lastGainDb += changeDb;
}

void AutomaticGainControl::applyGain(Block &block, int channels, float gainFactor)
{
    const float from = std::exchange(appliedGainFactor, gainFactor);
    if (from == gainFactor && std::abs(gainFactor - 1.0f) <= 1.0f / 32767.0f)
        return;

    // ramp over the block so a change doesn't click
    const float step = (gainFactor - from) / BLOCK_SAMPLES;
    for (int c = 0; c < channels; c++) {
        float gain = from;
        for (float &sample : block[c]) {
            sample *= gain;
            gain += step;
        }
    }
}

} // namespace Audio
} // namespace Core
} // namespace Acheron
