#include "FrameCost.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message)
{
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void checkLateQueries()
{
    dblui::FrameCosts costs;
    costs.CPU(0, 1);
    costs.CPU(1, 2);
    const auto frame = costs.Begin();
    costs.Begin();
    costs.Begin();
    costs.Seal();
    require(costs.gpuFrames == 0, "Counted an incomplete GPU frame");
    costs.Resolve(frame, 0, .2, true);
    costs.Resolve(frame, 1, .3, true);
    costs.Resolve(frame, 2, .4, true);
    require(costs.gpuFrames == 1 && std::abs(costs.gpuMax - .9) < 1e-9 && costs.cpuMax == 3,
            "Frame cost omitted a stage");

    const auto invalid = costs.Begin();
    costs.Seal();
    costs.Seal();
    costs.Resolve(invalid, 1, 1, false);
    require(costs.gpuFrames == 2 && costs.droppedFrames == 1, "Invalid or empty frame counted incorrectly");
    const auto skipped = costs.Begin();
    costs.Skip();
    costs.Seal();
    costs.Resolve(skipped, 1, 2, true);
    require(costs.gpuFrames == 2 && costs.droppedFrames == 2, "Counted a partially measured frame");
}

void checkSampling()
{
    dblui::FrameCosts costs;
    costs.sampleInterval = 16;
    for (int i = 0; i < 64; ++i) {
        costs.CPU(0, 2);
        if (costs.Selected()) {
            const auto frame = costs.Begin();
            costs.Resolve(frame, 1, 3, true);
        }
        costs.Seal();
    }
    require(costs.cpuFrames == 64 && costs.cpuSum[0] == 128, "CPU time omitted unsampled frames");
    require(costs.gpuFrames == 4 && costs.gpuSum[1] == 12 && costs.gpuMax == 3 && !costs.droppedFrames,
            "GPU cost included unsampled frames");

    for (int i = 0; i < 416; ++i) {
        costs.Seal();
    }
    require(costs.gpuFrames == 30 && costs.Reliable(), "Rejecting valid empty sampled frames");
    for (int i = 0; i < 32; ++i) {
        if (costs.Selected()) {
            costs.Begin();
        }
        costs.Seal();
    }
    require(!costs.Reliable(), "Reported stale GPU measurements as reliable");
}
}

int main() try
{
    checkLateQueries();
    checkSampling();
    return 0;
}
catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
