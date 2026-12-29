#include "harness.h"

int main() {
    runListenerAudioTests();
    runPingProbeTests();
    runStateLatencyTests();
    runMasterUiTests();
    runLiveNullTests();
    runNullOracleTests();
    std::cout << "ALL PDCFIXER VST3 NULL AUDIO & PHASE-SHIFT TESTS PASSED (0.0f BIT-EXACT, 0.0 rad)!" << std::endl;
    return 0;
}
