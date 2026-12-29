#include "harness.h"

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
}
