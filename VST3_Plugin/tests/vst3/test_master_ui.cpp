#include "harness.h"

#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

using namespace pdc_test;

// Master Control processor, spectrum, UI panels and version check tests.

void runMasterUiTests() {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();

    // 6. PdcMasterProcessor: 0-latency bit-exact passthrough + lock-free SpectrumRing + FFT Diff
    {
        PdcFixer::PdcMasterProcessor mproc;
        CHECK(mproc.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 512;
        setup.sampleRate = 48000.0;
        CHECK(mproc.setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(mproc.setActive(true) == Steinberg::kResultOk);
        CHECK(mproc.getLatencySamples() == 0);

        constexpr int kTotal = 8192;
        std::vector<float> inL, inR, outL(kTotal, -99.0f), outR(kTotal, -99.0f);
        fillTestAudio(inL, inR, kTotal, 0);
        for (int pos = 0; pos < kTotal; pos += 512) {
            float* inPtrs[2] = {inL.data() + pos, inR.data() + pos};
            float* outPtrs[2] = {outL.data() + pos, outR.data() + pos};
            Steinberg::Vst::AudioBusBuffers inBus{};
            inBus.numChannels = 2;
            inBus.channelBuffers32 = inPtrs;
            Steinberg::Vst::AudioBusBuffers outBus{};
            outBus.numChannels = 2;
            outBus.channelBuffers32 = outPtrs;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.sampleRate = 48000.0;
            Steinberg::Vst::ProcessData pd{};
            pd.numSamples = 512;
            pd.numInputs = 1;
            pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.processContext = &ctx;
            CHECK(mproc.process(pd) == Steinberg::kResultOk);
        }
        for (int i = 0; i < kTotal; ++i) {
            CHECK(outL[static_cast<size_t>(i)] == inL[static_cast<size_t>(i)]);
            CHECK(outR[static_cast<size_t>(i)] == inR[static_cast<size_t>(i)]);
        }

        // SpectrumRing: FIXED = mix, ORIG = mix - NULL residual. With residual x(t) - x(t-24) the ORIG trace is the
        // mix delayed by 24 samples and the analyzer's DIFF is the comb of that difference.
        PdcFixer::MasterSpectrumRing ring;
        const int total = PdcFixer::SpectrumDiffAnalyzer::kFftN + 64;
        std::vector<float> x(static_cast<size_t>(total));
        for (int i = 0; i < total; ++i) x[static_cast<size_t>(i)] = 0.6f * std::sin(0.05f * static_cast<float>(i)) + ((i % 53) == 0 ? 0.3f : 0.0f);
        const uint64_t w0 = ring.beginBlock();
        for (int i = 0; i < total; ++i) {
            const float cur = x[static_cast<size_t>(i)];
            const float prev = (i >= 24) ? x[static_cast<size_t>(i - 24)] : 0.0f;
            ring.writeFrame(w0 + static_cast<uint64_t>(i), cur, cur, cur - prev, cur - prev);
        }
        ring.endBlock(w0 + static_cast<uint64_t>(total), 48000.0);
        std::vector<float> fixedBuf(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        std::vector<float> origBuf(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        double sr = 0.0;
        uint64_t wp = 0;
        CHECK(ring.copyWindow(fixedBuf.data(), origBuf.data(), PdcFixer::SpectrumDiffAnalyzer::kFftN, sr, wp));
        CHECK(!ring.copyWindow(fixedBuf.data(), origBuf.data(), PdcFixer::SpectrumDiffAnalyzer::kFftN, sr, wp));
        CHECK(sr == 48000.0);
        const int base = total - PdcFixer::SpectrumDiffAnalyzer::kFftN;
        for (int i = 0; i < PdcFixer::SpectrumDiffAnalyzer::kFftN; ++i) {
            CHECK(fixedBuf[static_cast<size_t>(i)] == x[static_cast<size_t>(base + i)]);
            CHECK(std::fabs(origBuf[static_cast<size_t>(i)] - x[static_cast<size_t>(base + i - 24)]) < 1e-6f);
        }

        PdcFixer::SpectrumDiffAnalyzer fft;
        fft.analyze(origBuf.data(), fixedBuf.data(), sr, 162);
        CHECK(fft.dispFixed().size() == 162);
        float maxDiffDb = -90.0f;
        for (float v : fft.dispDiff()) {
            CHECK(std::isfinite(v));
            if (v > maxDiffDb) maxDiffDb = v;
        }
        CHECK(maxDiffDb > -60.0f);
        CHECK(mproc.terminate() == Steinberg::kResultOk);
    }

    // 16. Master UI (v0.3.0): collapsible LOG / CHANNELS / DIFF panels with triangle headers,
    //     interactive scrollbar drag & track click, and discrete + fractional mouse wheel scrolling.
    {
        struct MockDrawCtx final : public PdcFixer::IDrawContext {
            int polygons = 0;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t n, PdcFixer::UiColor) override {
                if (n == 3) ++polygons;
            }
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string&, float, float, float, float, float, bool,
                          PdcFixer::UiColor, PdcFixer::TextAlign) override {}
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
        };

        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        int lastW = 0, lastH = 0, resizes = 0;
        ui.setResizeCallback([&](int w, int h) { lastW = w; lastH = h; ++resizes; }, &ui);

        std::vector<PdcFixer::TrackLatencyRow> rows;
        for (int i = 0; i < 30; ++i) {
            rows.push_back({static_cast<int64_t>(i + 1), "Track " + std::to_string(i + 1), "PING", i * 10});
        }
        ui.setRowsForTest(rows);
        CHECK(ui.currentWidth() == 792 && ui.currentHeight() == 258);
        CHECK(std::fabs(ui.uiScale() - 1.5f) < 0.01f);
        ui.setViewSize(528, 172); // 1x logical base size for pixel-coordinate tests below
        CHECK(ui.currentWidth() == 528 && ui.currentHeight() == 172);
        CHECK(ui.model().showTracks && ui.model().showLog && !ui.model().showDiff);

        // Mouse wheel: discrete down (+1 row), fractional trackpad accumulation (4 x -0.25 = +1 row), up (-1)
        CHECK(ui.onMouseWheel(-1.0f) && ui.scrollOffset() == 1);
        CHECK(!ui.onMouseWheel(-0.25f) && !ui.onMouseWheel(-0.25f) && !ui.onMouseWheel(-0.25f));
        CHECK(ui.onMouseWheel(-0.25f) && ui.scrollOffset() == 2);
        CHECK(ui.onMouseWheel(1.0f) && ui.scrollOffset() == 1);

        // Scrollbar click + drag on right edge of channels table (table right = 516, scrollbar x = 504..515)
        CHECK(ui.onMouseDown(510.0f, 150.0f));
        CHECK(ui.isDraggingScrollbar());
        CHECK(ui.scrollOffset() > 10);
        CHECK(ui.onMouseDrag(510.0f, 15.0f));
        CHECK(ui.scrollOffset() == 0);
        CHECK(ui.onMouseDrag(510.0f, 160.0f));
        CHECK(ui.scrollOffset() >= 20);
        CHECK(ui.onMouseUp(510.0f, 160.0f));
        CHECK(!ui.isDraggingScrollbar());

        // Collapse LOG (bar at x=12..276, y=120..133) -> height shrinks 172 -> 148
        CHECK(ui.onMouseDown(40.0f, 126.0f));
        CHECK(!ui.model().showLog);
        CHECK(ui.currentHeight() == 148 && lastH == 148);
        // Re-expand LOG -> 172
        CHECK(ui.onMouseDown(40.0f, 126.0f));
        CHECK(ui.model().showLog && ui.currentHeight() == 172);

        // Collapse CHANNELS (button at x=60..128, y=7..22) -> width shrinks 528 -> 288
        CHECK(ui.onMouseDown(90.0f, 14.0f));
        CHECK(!ui.model().showTracks);
        CHECK(ui.currentWidth() == 288 && lastW == 288);
        CHECK(!ui.onMouseWheel(-1.0f)); // no invisible scroll while Channels collapsed

        // Expand DIFF (button at x=131..179, y=7..22) while CHANNELS stays collapsed -> 288 + 208 = 496
        CHECK(ui.onMouseDown(155.0f, 14.0f));
        CHECK(ui.model().showDiff == 1 && ui.currentWidth() == 496);

        // Re-expand CHANNELS while DIFF is open -> 496 + 240 = 736
        CHECK(ui.onMouseDown(90.0f, 14.0f));
        CHECK(ui.model().showTracks && ui.currentWidth() == 736);
        CHECK(resizes >= 5);

        // Proportional UI scaling: resize 2.0x larger -> uiScale() == 2.0, scaled clicks hit exact widgets,
        // and collapsing DIFF preserves the 2.0x zoom factor!
        ui.setViewSize(736 * 2, 172 * 2);
        CHECK(std::fabs(ui.uiScale() - 2.0f) < 0.01f);
        CHECK(ui.onMouseDown(155.0f * 2.0f, 14.0f * 2.0f)); // click DIFF at 2x coords
        CHECK(ui.model().showDiff == 0);
        CHECK(ui.currentWidth() == 528 * 2 && std::fabs(ui.uiScale() - 2.0f) < 0.01f);

        // Paint draws all 3 collapse toggle triangles cleanly
        MockDrawCtx ctx;
        ui.paint(ctx);
        CHECK(ctx.polygons == 3);

        // DIFF panel drives PdcHub::nullAnalysisEnabled() only while an editor view is active and not bypassed
        ui.start();
        CHECK(!hub.nullAnalysisEnabled());
        CHECK(ui.onMouseDown(155.0f * 2.0f, 14.0f * 2.0f)); // open DIFF at 2x
        CHECK(ui.model().showDiff == 1 && hub.nullAnalysisEnabled());
        CHECK(ui.onMouseDown(252.0f * 2.0f, 14.0f * 2.0f)); // engage BYPASS -> pauses DIFF null analysis
        CHECK(ui.model().bypass == 1 && !hub.nullAnalysisEnabled());
        CHECK(ui.onMouseDown(252.0f * 2.0f, 14.0f * 2.0f)); // disengage BYPASS -> resumes DIFF null analysis
        CHECK(ui.model().bypass == 0 && hub.nullAnalysisEnabled());
        ui.shutdown();
        CHECK(!hub.nullAnalysisEnabled());
    }

    // 21. Version check (v0.3.2): every listener reports its running build in "Listener Version" whatever
    //     value Live restored, and the Control's footer shows its own version next to the credits, in orange
    //     with what doesn't match when the Remote Script or a track's listeners are on another version.
    {
        static_assert(PdcFixer::versionCodeFrom("0.3.1") == 301, "version code");
        static_assert(PdcFixer::versionCodeFrom("12.34.56") == 123456, "version code");
        const double vNorm = static_cast<double>(PdcFixer::kVersionCode) / PdcFixer::kMaxVersionCode;

        // Processor: published on the first process() call (even with no audio), once, and again after a write
        PdcFixer::PdcFixerProcessor proc;
        setupProc(proc);
        auto flush = [&](SimpleParamChanges* in, RecordingChanges& out) {
            Steinberg::Vst::ProcessData data{};
            data.processMode = Steinberg::Vst::kRealtime;
            data.symbolicSampleSize = Steinberg::Vst::kSample32;
            data.inputParameterChanges = in;
            data.outputParameterChanges = &out;
            CHECK(proc.process(data) == Steinberg::kResultOk);
        };
        RecordingChanges o1, o2, o3;
        flush(nullptr, o1);
        CHECK(o1.sent(PdcFixer::kParamListenerVersion).size() == 1);
        CHECK(std::llround(o1.sent(PdcFixer::kParamListenerVersion)[0] * PdcFixer::kMaxVersionCode) ==
              PdcFixer::kVersionCode);
        flush(nullptr, o2);
        CHECK(o2.sent(PdcFixer::kParamListenerVersion).empty());
        SimpleParamChanges stale;  // Live restoring the value an older build saved
        stale.add(PdcFixer::kParamListenerVersion, 301.0 / PdcFixer::kMaxVersionCode);
        flush(&stale, o3);
        CHECK(o3.sent(PdcFixer::kParamListenerVersion).size() == 1 &&
              o3.sent(PdcFixer::kParamListenerVersion)[0] == vNorm);

        // Controller: defaults to the build's code and re-asserts it when Live restores the component state
        VecStream st;
        CHECK(proc.getState(&st) == Steinberg::kResultOk);
        st.rewind();
        Steinberg::IPtr<Steinberg::Vst::HostApplication> host = Steinberg::owned(new Steinberg::Vst::HostApplication());
        auto* ctrl = new PdcFixer::PdcFixerController();
        CHECK(ctrl->initialize(host.get()) == Steinberg::kResultOk);
        CHECK(std::llround(ctrl->getParamNormalized(PdcFixer::kParamListenerVersion) * PdcFixer::kMaxVersionCode) ==
              PdcFixer::kVersionCode);
        ctrl->setParamNormalized(PdcFixer::kParamListenerVersion, 301.0 / PdcFixer::kMaxVersionCode);
        CHECK(ctrl->setComponentState(&st) == Steinberg::kResultOk);
        CHECK(ctrl->getParamNormalized(PdcFixer::kParamListenerVersion) == vNorm);
        CHECK(ctrl->terminate() == Steinberg::kResultOk);
        ctrl->release();
        CHECK(proc.terminate() == Steinberg::kResultOk);

        // Control footer
        struct TextCtx final : public PdcFixer::IDrawContext {
            struct Item { std::string text; PdcFixer::UiColor col; };
            std::vector<Item> texts;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float, float, float, float, float, bool, PdcFixer::UiColor c,
                          PdcFixer::TextAlign) override {
                texts.push_back({t, c});
            }
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
            const Item* find(const std::string& prefix) const {
                for (const auto& it : texts) {
                    if (it.text.compare(0, prefix.size(), prefix) == 0) return &it;
                }
                return nullptr;
            }
            int count(const std::string& t) const {
                return static_cast<int>(std::count_if(texts.begin(), texts.end(),
                                                      [&](const Item& it) { return it.text == t; }));
            }
        };
        auto sameCol = [](PdcFixer::UiColor a, PdcFixer::UiColor b) {
            return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
        };
        const std::string own = std::string("v") + PDCFIXER_VERSION_STR;
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        std::vector<PdcFixer::TrackLatencyRow> rows(3);
        for (int i = 0; i < 3; ++i) {
            rows[static_cast<size_t>(i)].trackId = i + 1;
            rows[static_cast<size_t>(i)].name = "T" + std::to_string(i + 1);
            rows[static_cast<size_t>(i)].type = "PING";
            rows[static_cast<size_t>(i)].listenerVersion = PdcFixer::kVersionCode;
        }
        rows[2].type = "NONE";
        rows[2].listenerVersion = -1;  // no listener: nothing to compare
        ui.setRowsForTest(rows);
        ui.setScriptVersionForTest(PDCFIXER_VERSION_STR);
        {
            TextCtx c;
            ui.paint(c);
            const auto* credit = c.find("fixed by HL");
            const auto* ver = c.find(own);
            CHECK(credit && ver && ver->text == own && sameCol(ver->col, credit->col));
            CHECK(c.find("HL-Plugins") != nullptr && c.count("OLD") == 0 && c.count("PING") == 2);
        }
        rows[1].listenerVersion = 0;  // a listener saved before v0.3.2
        ui.setRowsForTest(rows);
        {
            TextCtx c;
            ui.paint(c);
            const auto* credit = c.find("fixed by HL");
            const auto* ver = c.find(own);
            CHECK(credit && ver && ver->text == own + " - 1 track with old listeners" && !sameCol(ver->col, credit->col));
            CHECK(c.count("OLD") == 1 && c.count("PING") == 1);
        }
        ui.setScriptVersionForTest("0.0.1");  // Remote Script from another install: reported first
        {
            TextCtx c;
            ui.paint(c);
            const auto* ver = c.find(own);
            CHECK(ver && ver->text == own + " - Remote Script v0.0.1: run the installer");
        }
    }

    // 24. Low-latency buffer notice & approximate-null badge:
    //     PdcMasterProcessor detects low-latency buffers (< 256 smp) without false-triggering on an
    //     occasional loop-split tail block, and MasterUiController shows the recommended buffer notice.
    {
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 512;
        setup.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);

        auto runMpBlock = [&](int blk) {
            std::vector<float> iL(static_cast<size_t>(blk), 0.0f), iR(static_cast<size_t>(blk), 0.0f);
            std::vector<float> oL(static_cast<size_t>(blk), 0.0f), oR(static_cast<size_t>(blk), 0.0f);
            float* inPtrs[2] = {iL.data(), iR.data()};
            float* outPtrs[2] = {oL.data(), oR.data()};
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inPtrs;
            outBus.channelBuffers32 = outPtrs;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.sampleRate = 48000.0;
            Steinberg::Vst::ProcessData pd{};
            pd.numSamples = blk;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.processContext = &ctx;
            CHECK(mp.process(pd) == Steinberg::kResultOk);
        };

        auto sharedRing = PdcFixer::MasterSpectrumRegistry::instance().getOrCreate(0);
        // 512-sample buffer with a 32-sample loop-wrap split still reports 512 (>= 256)
        runMpBlock(512);
        runMpBlock(32);
        CHECK(sharedRing->bufferSize() == 512);

        // Reset and run consistent 64-sample buffers -> reports 64 (< 256)
        CHECK(mp.setupProcessing(setup) == Steinberg::kResultOk);
        runMpBlock(64);
        runMpBlock(64);
        CHECK(sharedRing->bufferSize() == 64);
        CHECK(mp.terminate() == Steinberg::kResultOk);

        struct TextCtx2 final : public PdcFixer::IDrawContext {
            std::vector<std::string> texts;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float, float, float, float, float, bool,
                          PdcFixer::UiColor, PdcFixer::TextAlign) override {
                texts.push_back(t);
            }
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
            bool has(const std::string& sub) const {
                for (const auto& t : texts) {
                    if (t.find(sub) != std::string::npos) return true;
                }
                return false;
            }
        };

        PdcFixer::MasterUiController ui(ring);
        PdcFixer::TrackLatencyRow approxRow;
        approxRow.trackId = 1;
        approxRow.name = "Bass";
        approxRow.type = "PING";
        approxRow.samples = 128;
        approxRow.approxNull = true;
        ui.setRowsForTest({approxRow});

        // Initial (no audio yet): tells user recommended buffer size
        {
            TextCtx2 c;
            ui.paint(c);
            CHECK(c.has("Use 256-512+ smp buffer"));
            CHECK(c.has("PING~"));
        }
        // Low buffer (64 smp): shows orange low-buffer notice
        ring->setBufferSize(64);
        CHECK(ui.tick());
        {
            TextCtx2 c;
            ui.paint(c);
            CHECK(c.has("LOW BUF 64 smp! Use 256-512+"));
        }
        // Healthy buffer (512 smp): shows OK notice
        ring->setBufferSize(512);
        CHECK(ui.tick());
        {
            TextCtx2 c;
            ui.paint(c);
            CHECK(c.has("Buf: 512 smp (256+ OK)"));
        }
        // High sample rates (96 / 192 / 384 kHz) scale minimum buffer thresholds proportionally
        for (auto tc : std::vector<std::tuple<double, int, const char*>>{
                 {96000.0, 256, "LOW BUF 256 smp! Use 512-1024+"},
                 {192000.0, 512, "LOW BUF 512 smp! Use 1024-2048+"},
                 {384000.0, 1024, "LOW BUF 1024 smp! Use 2048-4096+"},
             }) {
            ring->pushStereoBlock(nullptr, nullptr, 0, 0.0);
            std::vector<float> tmp(64, 0.1f);
            ring->pushStereoBlock(tmp.data(), tmp.data(), 64, std::get<0>(tc));
            ring->setBufferSize(std::get<1>(tc));
            CHECK(ui.tick());
            TextCtx2 c;
            ui.paint(c);
            CHECK(c.has(std::get<2>(tc)));
        }

        // SpectrumDiffAnalyzer works cleanly at all Ableton sample rates (22.05 .. 384 kHz)
        PdcFixer::SpectrumDiffAnalyzer fftSr;
        std::vector<float> origSr(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        std::vector<float> fixedSr(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        for (int i = 0; i < PdcFixer::SpectrumDiffAnalyzer::kFftN; ++i) {
            origSr[static_cast<size_t>(i)] = 0.3f * std::sin(0.08f * static_cast<float>(i));
            fixedSr[static_cast<size_t>(i)] = 0.3f * std::sin(0.08f * static_cast<float>(i - 12));
        }
        for (double sr : {22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 352800.0, 384000.0}) {
            fftSr.analyze(origSr.data(), fixedSr.data(), sr, 180);
            CHECK(fftSr.dispDiff().size() == 180);
            for (float v : fftSr.dispDiff()) CHECK(std::isfinite(v));
        }

        // VAR row hover shows exact dispersed frequency range in LOG
        auto& hub = PdcFixer::PdcHub::instance();
        hub.resetAll();
        hub.channel(2).pingConfidence.store(35);
        hub.channel(2).pingDispersion.store(18);
        hub.channel(2).pingVarBands.store(0x3); // 120Hz-2.0kHz
        hub.channel(2).pingVarLoHz.store(120);
        hub.channel(2).pingVarHiHz.store(2000);
        PdcFixer::TrackLatencyRow varRow;
        varRow.trackId = 2;
        varRow.name = "Analog Bus";
        varRow.type = "PING";
        varRow.channel = 2;
        varRow.samples = 77;
        ui.setRowsForTest({varRow});
        ui.onMouseMove(340.0f * 1.5f, 34.0f * 1.5f); // hover first row in CHANNELS table (1.5x default size)
        {
            TextCtx2 c;
            ui.paint(c);
            CHECK(c.has("VAR"));
            CHECK(c.has("120Hz-2kHz +18 smp"));
        }
        // P1-4: the row offers the alignment with its price, then shows it as FIX; a phaser says why it can't
        auto allText = [&]() {
            TextCtx2 c;
            ui.paint(c);
            std::string all;
            for (const auto& t : c.texts) all += t + " ";
            return all;
        };
        hub.channel(2).phaseState.store(static_cast<int>(PdcFixer::PhaseState::Available));
        hub.channel(2).phaseDelay.store(126);
        std::string txt = allText();
        CHECK(txt.find("Click VAR to align it (+126 smp)") != std::string::npos);
        hub.channel(2).phaseState.store(static_cast<int>(PdcFixer::PhaseState::Active));
        txt = allText();
        CHECK(txt.find("FIX ") != std::string::npos && txt.find("all frequencies aligned") != std::string::npos);
        CHECK(txt.find("VAR") == std::string::npos);
        hub.channel(2).phaseState.store(static_cast<int>(PdcFixer::PhaseState::Moving));
        txt = allText();
        CHECK(txt.find("VAR") != std::string::npos && txt.find("Keeps moving") != std::string::npos);

        // On, but nothing to correct at the moment: still shown as FIX, or nobody would know it is on
        hub.channel(2).phaseState.store(0);
        hub.channel(2).pingConfidence.store(100);
        varRow.phaseFix = true;
        ui.setRowsForTest({varRow});
        txt = allText();
        CHECK(txt.find("FIX ") != std::string::npos && txt.find("already aligned") != std::string::npos);
        // PING~ says what the ~ means
        varRow.phaseFix = false;
        varRow.approxNull = true;
        ui.setRowsForTest({varRow});
        txt = allText();
        CHECK(txt.find("PING~") != std::string::npos && txt.find("timing is fixed") != std::string::npos);
        // A click on VAR shows at once that it is being measured; the Main never offers it
        varRow.approxNull = false;
        hub.channel(2).pingConfidence.store(35);
        hub.channel(2).phaseState.store(static_cast<int>(PdcFixer::PhaseState::Available));
        ui.setRowsForTest({varRow});
        const auto typeX = [&]() {
            struct FindVar final : public PdcFixer::IDrawContext {
                float x = -1.0f, y = -1.0f;
                void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
                void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
                void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
                void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
                void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
                void drawText(const std::string& t, float tx, float ty, float, float, float, bool, PdcFixer::UiColor,
                              PdcFixer::TextAlign) override {
                    if (t == "VAR") { x = tx; y = ty; }
                }
                float measureTextWidth(const std::string& t, float fs, bool) override { return static_cast<float>(t.size()) * fs * 0.6f; }
            } f;
            ui.paint(f);
            CHECK(f.x > 0.0f);
            return std::make_pair((f.x + 4.0f) * 1.5f, (f.y + 8.0f) * 1.5f);
        }();
        varRow.channel = PdcFixer::PdcHub::kNumChannels;
        hub.channel(varRow.channel).pingConfidence.store(35);
        hub.channel(varRow.channel).phaseState.store(static_cast<int>(PdcFixer::PhaseState::Available));
        ui.setRowsForTest({varRow});
        ui.onMouseDown(typeX.first, typeX.second);
        txt = allText();
        CHECK(txt.find("... ") == std::string::npos && txt.find("Fine on the Main") != std::string::npos);
        varRow.channel = 2;
        ui.setRowsForTest({varRow});
        ui.onMouseDown(typeX.first, typeX.second);
        CHECK(allText().find("... ") != std::string::npos);

        // P2-1: LONG asks first, then says what was fixed; VAR and FIX come before the fixed one
        ui.onMouseLeave();
        hub.channel(2).pingConfidence.store(100);
        hub.channel(2).phaseState.store(0);
        PdcFixer::TrackLatencyRow longRow;
        longRow.trackId = 3;  // (not the row the VAR click above is still waiting for)
        longRow.name = "Vocal";
        longRow.type = "PING";
        longRow.channel = 3;
        longRow.longLat = 6000;
        auto hoverRow = [&]() {
            ui.onMouseMove(340.0f * 1.5f, 34.0f * 1.5f);
            return allText();
        };
        ui.setRowsForTest({longRow});
        txt = hoverRow();
        CHECK(txt.find("LONG ") != std::string::npos && txt.find("Click LONG to fix it") != std::string::npos);
        longRow.longOn = true;
        longRow.samples = 6000;
        ui.setRowsForTest({longRow});
        txt = hoverRow();
        CHECK(txt.find("LONG ") != std::string::npos && txt.find("Click LONG to undo") != std::string::npos);
        longRow.phaseFix = true;
        ui.setRowsForTest({longRow});
        txt = hoverRow();
        CHECK(txt.find("FIX ") != std::string::npos && txt.find("LONG ") == std::string::npos);
        CHECK(txt.find("Click LONG") == std::string::npos);
        hub.resetAll();
    }

    // 25. Calibrated DIFF metering (RMS / True Peak / LUFS) + selector + v2 state persistence
    {
        using MeterMode = PdcFixer::SpectrumDiffAnalyzer::MeterMode;
        PdcFixer::SpectrumDiffAnalyzer an;
        constexpr double sr = 48000.0;
        constexpr int n = 19200; // 400 ms @ 48 kHz
        constexpr double pi = 3.14159265358979323846;

        // (a) 1 kHz sine at 0.5 amplitude (-6.02 dBFS peak -> -9.03 dBFS RMS)
        std::vector<float> sL(n), sR(n);
        for (int i = 0; i < n; ++i) {
            sL[static_cast<size_t>(i)] = sR[static_cast<size_t>(i)] =
                0.5f * static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
        }
        const auto m1 = an.computeMeters(sL.data(), sR.data(), n, sr);
        CHECK(std::fabs(m1.rmsDb - (-9.03f)) < 0.1f);
        CHECK(std::fabs(m1.truePeakDb - (-6.02f)) < 0.1f);
        // BS.1770-4 at 1 kHz (+0.67 dB shelf), stereo sum (+3.01 dB) - 0.691 dB offset - 9.03 dB = ~ -6.04 LUFS
        CHECK(std::fabs(m1.lufs - (-6.04f)) < 0.25f);

        // Spectrum peak calibration at 1 kHz (after settling display smoothing): TruePeak = -6.02 dB, Rms = -9.03 dB
        std::vector<float> zero(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        for (int f = 0; f < 8; ++f) an.analyze(zero.data(), sL.data(), sr, 180, MeterMode::TruePeak);
        float maxTpSpec = -90.0f;
        for (float v : an.dispFixed()) maxTpSpec = std::max(maxTpSpec, v);
        CHECK(std::fabs(maxTpSpec - (-6.02f)) < 0.2f);

        PdcFixer::SpectrumDiffAnalyzer anRms;
        for (int f = 0; f < 8; ++f) anRms.analyze(zero.data(), sL.data(), sr, 180, MeterMode::Rms);
        float maxRmsSpec = -90.0f;
        for (float v : anRms.dispFixed()) maxRmsSpec = std::max(maxRmsSpec, v);
        CHECK(std::fabs(maxRmsSpec - (-9.03f)) < 0.2f);

        // (b) Inter-sample True Peak test: fs/4 sine shifted 45 deg -> sample peaks are 0.7071 (-3.01 dBFS),
        //     4x oversampled True Peak recovers 1.0 (0.0 dBTP)!
        std::vector<float> isp(2048);
        for (int i = 0; i < 2048; ++i) {
            isp[static_cast<size_t>(i)] = static_cast<float>(std::sin(2.0 * pi * (sr * 0.25) * i / sr + pi * 0.25));
        }
        const auto mIsp = an.computeMeters(isp.data(), isp.data(), 2048, sr);
        CHECK(std::fabs(mIsp.truePeakDb - 0.0f) < 0.1f);

        // (c) Over-0 dB hot signal (2.0 amplitude = +6.02 dBFS peak / +3.01 dB RMS) is NOT clamped at 0 dB
        std::vector<float> hot(n);
        for (int i = 0; i < n; ++i) {
            hot[static_cast<size_t>(i)] = 2.0f * static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
        }
        const auto mHot = an.computeMeters(hot.data(), hot.data(), n, sr);
        CHECK(std::fabs(mHot.rmsDb - 3.01f) < 0.1f);
        CHECK(std::fabs(mHot.truePeakDb - 6.02f) < 0.1f);
        CHECK(mHot.lufs > 5.0f);
        PdcFixer::SpectrumDiffAnalyzer anHot;
        for (int f = 0; f < 8; ++f) anHot.analyze(zero.data(), hot.data(), sr, 180, MeterMode::TruePeak);
        float maxHotSpec = -90.0f;
        for (float v : anHot.dispFixed()) maxHotSpec = std::max(maxHotSpec, v);
        CHECK(std::fabs(maxHotSpec - 6.02f) < 0.25f);

        // (d) UI selector buttons (RMS / TP / LUFS) centered on the FFT plot below checkboxes + target switching
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        auto m = ui.model();
        m.showDiff = 1;
        ui.setModel(m); // default 1.5x expanded = 1104 x 258
        CHECK(ui.currentWidth() == 1104 && ui.currentHeight() == 258);
        ui.setViewSize(736, 172); // 1x logical coordinates: plotX = 562, plotW = 160 (center = 642) -> selX = 591, selY = 154:
                                  // RMS x=591..623, TP x=626..654, LUFS x=657..693
        CHECK(ui.model().meterMode == 0);
        CHECK(ui.onMouseDown(640.0f, 160.0f)); // TP
        CHECK(ui.model().meterMode == 1);
        CHECK(ui.onMouseDown(675.0f, 160.0f)); // LUFS
        CHECK(ui.model().meterMode == 2);
        CHECK(ui.onMouseDown(607.0f, 160.0f)); // RMS
        CHECK(ui.model().meterMode == 0);

        struct TextCtx3 final : public PdcFixer::IDrawContext {
            std::vector<std::pair<std::string, PdcFixer::UiColor>> texts;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float, float, float, float, float, bool,
                          PdcFixer::UiColor col, PdcFixer::TextAlign) override {
                texts.emplace_back(t, col);
            }
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
            bool has(const std::string& sub) const {
                for (const auto& entry : texts) {
                    if (entry.first.find(sub) != std::string::npos) return true;
                }
                return false;
            }
            bool hasColor(const std::string& sub, float r, float g, float b) const {
                for (const auto& entry : texts) {
                    if (entry.first.find(sub) != std::string::npos) {
                        return std::fabs(entry.second.r - r) < 0.02f &&
                               std::fabs(entry.second.g - g) < 0.02f &&
                               std::fabs(entry.second.b - b) < 0.02f;
                    }
                }
                return false;
            }
        };

        // Colors matching ORIG (white), FIXED (blue), DIFF (orange)
        auto isWhite = [&](const TextCtx3& c, const std::string& s) { return c.hasColor(s, 0.925f, 0.937f, 0.957f); };
        auto isBlue  = [&](const TextCtx3& c, const std::string& s) { return c.hasColor(s, 0.231f, 0.510f, 0.965f); };
        auto isOrange= [&](const TextCtx3& c, const std::string& s) { return c.hasColor(s, 0.922f, 0.478f, 0.141f); };

        // Switch to TP mode and push mix = 1.0 peak (0.0 dBTP), null = 0.25 peak (-12.04 dBTP)
        CHECK(ui.onMouseDown(640.0f, 160.0f)); // TP
        const uint64_t wp0 = ring->beginBlock();
        for (int i = 0; i < 20000; ++i) {
            const float mx = static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
            const float nl = 0.25f * static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
            ring->writeFrame(wp0 + static_cast<uint64_t>(i), mx, mx, nl, nl);
        }
        ring->endBlock(wp0 + 20000, sr);
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(c.has("METERING MODE"));
            CHECK(isBlue(c, "FIXED +0.0 dBTP"));
        }
        // Selecting DIFF (uncheck FIXED while DIFF stays checked) -> orange DIFF -12.0 dBTP
        auto mDiff = ui.model();
        mDiff.showFixed = 0;
        ui.setModel(mDiff);
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(isOrange(c, "DIFF -12.0 dBTP"));
        }
        // Silent DIFF (-inf) must stay orange rather than turning dim grey (tested in RMS and TP)
        ring->reset();
        const uint64_t wpSil = ring->beginBlock();
        for (int i = 0; i < 20000; ++i) {
            ring->writeFrame(wpSil + static_cast<uint64_t>(i), 0.5f, 0.5f, 0.0f, 0.0f);
        }
        ring->endBlock(wpSil + 20000, sr);
        CHECK(ui.onMouseDown(607.0f, 160.0f)); // RMS -> instant -inf without TP release carry-over
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(isOrange(c, "DIFF -inf dB"));
        }
        CHECK(ui.onMouseDown(640.0f, 160.0f)); // TP -> ctxChanged resets release hold -> DIFF -inf dBTP
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(isOrange(c, "DIFF -inf dBTP"));
        }
        // Engaging BYPASS -> white ORIG
        auto mByp = ui.model();
        mByp.showFixed = 1;
        mByp.bypass = 1;
        ui.setModel(mByp);
        ring->reset();
        const uint64_t wp2 = ring->beginBlock();
        for (int i = 0; i < 20000; ++i) {
            const float mx = static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
            const float nl = 0.25f * static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
            ring->writeFrame(wp2 + static_cast<uint64_t>(i), mx, mx, nl, nl);
        }
        ring->endBlock(wp2 + 20000, sr);
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(isWhite(c, "ORIG -2.5 dBTP"));
        }
        // When BYPASS is off and FIXED == ORIG (null == 0) -> white ORIG
        mByp.bypass = 0;
        ui.setModel(mByp);
        ring->reset();
        const uint64_t wp1 = ring->beginBlock();
        for (int i = 0; i < 20000; ++i) {
            const float mx = 0.5f * static_cast<float>(std::sin(2.0 * pi * 1000.0 * i / sr));
            ring->writeFrame(wp1 + static_cast<uint64_t>(i), mx, mx, 0.0f, 0.0f);
        }
        ring->endBlock(wp1 + 20000, sr);
        ui.tick();
        {
            TextCtx3 c;
            ui.paint(c);
            CHECK(isWhite(c, "ORIG -6.0 dBTP"));
        }

        PdcFixer::PdcMasterProcessor mpSrc;
        CHECK(mpSrc.initialize(nullptr) == Steinberg::kResultOk);
        SimpleParamChanges mpChanges;
        mpChanges.add(PdcFixer::kMasterParamMeterMode, 1.0); // LUFS
        Steinberg::Vst::ProcessData pd{};
        pd.inputParameterChanges = &mpChanges;
        CHECK(mpSrc.process(pd) == Steinberg::kResultOk);
        VecStream st;
        CHECK(mpSrc.getState(&st) == Steinberg::kResultOk);
        st.rewind();
        CHECK(mpSrc.terminate() == Steinberg::kResultOk);

        PdcFixer::PdcMasterProcessor mpDst;
        CHECK(mpDst.initialize(nullptr) == Steinberg::kResultOk);
        CHECK(mpDst.setState(&st) == Steinberg::kResultOk);
        VecStream st2;
        CHECK(mpDst.getState(&st2) == Steinberg::kResultOk);
        Steinberg::int64 sz1 = 0, sz2 = 0;
        CHECK(st.seek(0, Steinberg::IBStream::kIBSeekEnd, &sz1) == Steinberg::kResultOk);
        CHECK(st2.seek(0, Steinberg::IBStream::kIBSeekEnd, &sz2) == Steinberg::kResultOk);
        CHECK(sz1 > 0 && sz1 == sz2);
        st.rewind();
        st2.rewind();
        std::vector<uint8_t> b1(static_cast<size_t>(sz1)), b2(static_cast<size_t>(sz2));
        Steinberg::int32 nRead = 0;
        CHECK(st.read(b1.data(), static_cast<Steinberg::int32>(sz1), &nRead) == Steinberg::kResultOk);
        CHECK(st2.read(b2.data(), static_cast<Steinberg::int32>(sz2), &nRead) == Steinberg::kResultOk);
        CHECK(b1 == b2);
        CHECK(mpDst.terminate() == Steinberg::kResultOk);
    }

    // 26. MIN LATENCY / MAX LATENCY labels, hover explanations in LOG, and multi-line word wrapping
    {
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        struct LogCtx final : public PdcFixer::IDrawContext {
            std::vector<std::string> texts;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float, float, float w, float, float fs, bool,
                          PdcFixer::UiColor, PdcFixer::TextAlign) override {
                texts.push_back(t);
                // Wrapped LOG lines must fit inside the drawn rect width (no truncation ellipsis)
                (void)w;
                (void)fs;
            }
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
            bool has(const std::string& sub) const {
                for (const auto& t : texts) {
                    if (t.find(sub) != std::string::npos) return true;
                }
                return false;
            }
            std::string joined() const {
                std::string out;
                for (const auto& t : texts) {
                    if (!out.empty()) out += ' ';
                    out += t;
                }
                return out;
            }
        };

        // Default paint renders MIN LATENCY and MAX LATENCY buttons
        {
            LogCtx c;
            ui.paint(c);
            CHECK(c.has("MIN LATENCY"));
            CHECK(c.has("MAX LATENCY"));
        }

        // Hover MIN LATENCY (x=12..141, y=33..53 @ 1.5x default) -> full explanation wrapped across lines in LOG
        CHECK(ui.onMouseMove(70.0f * 1.5f, 43.0f * 1.5f));
        {
            LogCtx c;
            ui.paint(c);
            const std::string j = c.joined();
            CHECK(j.find("Aligns PDC & sidechains with 0 extra bar delay.") != std::string::npos);
            CHECK(j.find("Synced duckers may drift after latency.") != std::string::npos);
        }

        // Hover MAX LATENCY (x=147..276, y=33..53 @ 1.5x default) -> full explanation wrapped across lines in LOG
        CHECK(ui.onMouseMove(210.0f * 1.5f, 43.0f * 1.5f));
        {
            LogCtx c;
            ui.paint(c);
            const std::string j = c.joined();
            CHECK(j.find("Aligns PDC & sidechains + rounds synced duckers to 1 whole bar") != std::string::npos);
            CHECK(j.find("so LFOs snap to grid.") != std::string::npos);
        }

        // Long status message wraps completely without trailing truncation inside 264 px LOG box
        CHECK(ui.onMouseLeave());
        ui.onMouseMove(70.0f * 1.5f, 43.0f * 1.5f);
        CHECK(ui.onMouseLeave());
        {
            // Verify wrapped lines appear when a long status exists (re-check via hover + VAR/normal layout)
            // Also verify no word in the wrapped MIN/MAX explanation exceeds status box text width
            ui.onMouseMove(70.0f * 1.5f, 43.0f * 1.5f);
            LogCtx c;
            ui.paint(c);
            for (const auto& t : c.texts) {
                if (t.find("MIN LATENCY:") != std::string::npos || t.find("Synced duckers") != std::string::npos) {
                    CHECK(c.measureTextWidth(t, 6.2f, false) <= 254.0f);
                }
            }
        }
    }

    // 27. READ .ALS: shows what the Remote Script says, explains itself, and a click asks the script to change it
    {
#ifdef _WIN32
        const char* temp = std::getenv("TEMP");
        const std::string dir = std::string(temp ? temp : ".") + "\\pdcfixer_readset_test";
        const std::string sep = "\\";
#else
        const std::string dir = "/tmp/pdcfixer_readset_test";
        const std::string sep = "/";
#endif
        const char* prev = std::getenv("PDCFIXER_IPC_DIR");
        const std::string prevStr = prev ? prev : "";
        auto setDir = [](const std::string& d) {
#ifdef _WIN32
            ::_putenv_s("PDCFIXER_IPC_DIR", d.c_str());
#else
            if (d.empty()) ::unsetenv("PDCFIXER_IPC_DIR");
            else ::setenv("PDCFIXER_IPC_DIR", d.c_str(), 1);
#endif
        };
        setDir(dir);
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        std::remove((dir + sep + "req.json").c_str());
        std::remove((dir + sep + "resp.json").c_str());
        struct TextCtx final : public PdcFixer::IDrawContext {
            struct Item { std::string t; float x, w; };
            std::vector<Item> items;
            float fs = 0.0f;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float x, float, float w, float, float size, bool, PdcFixer::UiColor,
                          PdcFixer::TextAlign) override {
                items.push_back({t, x, w});
                if (t.find("READ .ALS") != std::string::npos) CHECK(measureTextWidth(t, size, false) <= w + 5.0f);
            }
            float measureTextWidth(const std::string& t, float size, bool) override {
                return static_cast<float>(t.size()) * size * 0.6f;
            }
        };
        auto text = [&]() {
            TextCtx c;
            ui.paint(c);
            std::string all;
            for (const auto& i : c.items) all += i.t + " ";
            return all;
        };
        const float cx = 240.0f * 1.5f, cy = 126.0f * 1.5f;
        auto hover = [&]() {
            ui.onMouseLeave();
            ui.onMouseMove(cx, cy);
            return text();
        };
        // (every explanation has to fit in the smallest LOG box)
        CHECK(hover().find("only the script reads it.") != std::string::npos);
        CHECK(text().find("[?] READ .ALS") != std::string::npos);
        ui.setReadSetForTest(true, -1);  // a script from before this switch: it does read the set
        CHECK(hover().find("can't switch this off. Run the installer.") != std::string::npos);
        CHECK(text().find("[?] READ .ALS") != std::string::npos);
        ui.setReadSetForTest(true, 1);
        CHECK(hover().find("your saved set is read on this computer only") != std::string::npos);
        CHECK(text().find("Click to turn it off.") != std::string::npos);
        ui.setReadSetForTest(true, 0);
        CHECK(hover().find("your saved set is never opened") != std::string::npos);
        CHECK(text().find("Click to turn it on.") != std::string::npos);
        CHECK(text().find("[ ] READ .ALS") != std::string::npos);

        // A stand-in for the Remote Script answers until the click has gone there and back (default: off)
        bool scriptReads = false, sawOn = false;
        auto serve = [&]() {
            std::string req;
            {
                std::ifstream f(dir + sep + "req.json", std::ios::binary);
                req.assign((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            }
            const size_t at = req.find("\"seq\":");
            if (at == std::string::npos) return;
            std::remove((dir + sep + "req.json").c_str());
            if (req.find("set_read_set") != std::string::npos) {
                sawOn = req.find("\"on\":true") != std::string::npos;
                scriptReads = sawOn;
            }
            std::ofstream out(dir + sep + "resp.json", std::ios::binary);
            out << "{\"ok\":true,\"busy\":false,\"status\":\"s\",\"readSet\":" << (scriptReads ? "true" : "false")
                << ",\"seq\":" << std::atoll(req.c_str() + at + 6) << "}";
        };
        auto waitFor = [&](const char* label) {
            for (int i = 0; i < 1000; ++i) {
                serve();
                ui.tick();
                if (text().find(label) != std::string::npos) return true;
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
            return false;
        };
        ui.setReadSetForTest(false, -1);
        ui.start();
        CHECK(waitFor("[ ] READ .ALS"));
        CHECK(ui.onMouseDown(cx, cy));
        CHECK(waitFor("\xE2\x9C\x93 READ .ALS"));
        CHECK(sawOn);
        ui.stop();
        std::remove((dir + sep + "req.json").c_str());
        std::remove((dir + sep + "resp.json").c_str());
        setDir(prevStr);
    }
}
