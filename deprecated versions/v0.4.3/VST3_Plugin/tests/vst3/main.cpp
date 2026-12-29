#include "harness.h"

#include <cstdlib>
#include <filesystem>

int main() {
    // The tests' Master Controls write requests: never into the folder an open Live reads
    const std::string ipc = (std::filesystem::temp_directory_path() / "pdcfixer-tests-ipc").string();
#if defined(_WIN32)
    _putenv_s("PDCFIXER_IPC_DIR", ipc.c_str());
#else
    setenv("PDCFIXER_IPC_DIR", ipc.c_str(), 1);
#endif
    runListenerAudioTests();
    runPingProbeTests();
    runStateLatencyTests();
    runMasterUiTests();
    runLiveNullTests();
    runNullOracleTests();
    std::cout << "ALL PDCFIXER VST3 NULL AUDIO & PHASE-SHIFT TESTS PASSED (0.0f BIT-EXACT, 0.0 rad)!" << std::endl;
    return 0;
}
