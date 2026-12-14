#pragma once
// What pxs-core asks of the engine: the timelines (animation::Host) and the interactions (interaction::Host). Each is a face of its own
// that forwards to the engine, which keeps its Qt types; their paths are UTF-8.
#include <pxs/core/animation/host.h>
#include <pxs/core/interaction/runner.h>

#include "PxsNames.h"

class Engine;

class EngineAnimationHost final : public pxanim::Host
{
public:
    explicit EngineAnimationHost(Engine &e) : m_e(e) {}
    std::vector<ParamInfo> animatableParams(std::uint64_t holder) const override;
    std::vector<ParamInfo> animatableColors(std::uint64_t holder) const override;
    std::vector<ParamInfo> animatablePoints(std::uint64_t holder) const override;
    std::optional<std::pair<double, double>> externalAnimationRange(std::uint64_t holder, const std::string &path) const override;
    bool animParamValue(std::uint64_t holder, const std::string &path, double *value) const override;
    bool animColorValue(std::uint64_t holder, const std::string &path, std::array<double, 3> *value) const override;
    void waveAround(std::uint64_t holder, const std::string &path, double *center, double *amplitude) const override;
    pxanim::TrackModes trackModes(std::uint64_t holder, const std::string &path) const override;
    bool parameterInfo(std::uint64_t holder, const std::string &path, ParamInfo *info) const override;
    bool animationFilterSignal(const pxanim::Player::Key &key, double *input, std::vector<double> *stages) const override;

private:
    Engine &m_e;
};

class EngineInteractionHost final : public pxs::core::interaction::Host
{
public:
    explicit EngineInteractionHost(Engine &e) : m_e(e) {}
    bool info(std::uint64_t holder, const std::string &path, pxs::core::interaction::Info *out) const override;
    bool read(std::uint64_t holder, const std::string &path, double *value) const override;
    bool write(std::uint64_t holder, const std::string &path, const pxs::core::Value &value) override;
    bool writable(std::uint64_t holder) const override;
    void written(std::uint64_t holder, const std::string &path) override;
    bool writeOutput(const std::string &path, double value, bool action) override;
    bool rewritesEachFrame(const std::string &path) const override;
    void runConsequence(const pxs::core::interaction::Consequence &c, double sourceValue) override;
    void sendOsc(const pxs::core::interaction::Consequence &c, double sourceValue) override;
    double audioBand(bool input, double low, double high) override;
    double audioLevel(bool input) override;
    double audioOnset(bool input) override;
    pxs::core::interaction::OnsetFlux audioFlux(bool input) override;
    bool adsr(const std::string &key, std::array<double, 4> *values) const override;
    void fired(std::uint64_t interaction, bool met) override;

private:
    Engine &m_e;
};
