#pragma once
// Fans widget checks (fan_sensors.hpp). fanSelfTest runs in --self-test (codes 400-409) with fake
// source data only; checkFanRendering runs in --acceptance and draws the widget offscreen.

inline int fanSelfTest()
{
    using namespace fans;
    auto same = [](double a, double b) { return std::abs(a - b) < 1e-9; };
    // 400-402: RPM to rotation. Stopped at 0, slow near 1000, fast from 5000, never past the cap;
    // the phase follows elapsed time, wraps, and a long pause moves it at most a quarter second.
    if (turnsPerSecond(0) != 0 || turnsPerSecond(-20) != 0 || turnsPerSecond(NAN) != 0)
        return 400;
    const double slow = turnsPerSecond(1000), fast = turnsPerSecond(5000), top = turnsPerSecond(60000);
    if (!(slow > .3 && slow < .9) || !(fast > 1.4 && fast < MaxTurns) || !(top > fast && top <= MaxTurns) ||
        turnsPerSecond(2000) <= slow || blurAmount(1000) != 0 || blurAmount(3500) != 0 || blurAmount(7000) != 1 ||
        !(blurAmount(4750) > 0 && blurAmount(4750) < 1))
        return 401;
    {
        const double p = advancePhase(.9, 3000, .1);
        if (!(p >= 0 && p < 1) || !same(p, std::fmod(.9 + turnsPerSecond(3000) * .1, 1.)) || advancePhase(.5, 0, 1) != .5 ||
            !same(advancePhase(0, 6000, 30), advancePhase(0, 6000, .25)) || advancePhase(.25, 2000, -1) != .25)
            return 402;
        Fan percentOnly;
        percentOnly.percent = 50;
        Fan unknown;
        if (motionRpm(percentOnly) <= 0 || motionRpm(unknown) != 0)
            return 402;
    }
    // 403: default fans. A desktop shows its CPU fan (else the first fan) and its first GPU fan;
    // a laptop shows all of its fans. Laptops are found by chassis, else by a battery.
    {
        auto fan = [](const char *id, const char *role) {
            Fan f;
            f.id = id;
            f.role = role;
            return f;
        };
        const std::vector<Fan> desktop{fan("m:1", "system"), fan("m:2", "cpu"), fan("m:3", "system"), fan("n:0", "gpu"), fan("n:1", "gpu")};
        const std::vector<Fan> noCpu{fan("m:1", "system"), fan("m:2", "system"), fan("n:0", "gpu")};
        const std::vector<Fan> laptop{fan("l:cpu", "cpu"), fan("l:gpu", "gpu"), fan("l:mid", "system")};
        if (defaultSelection(desktop, false) != std::vector<std::string>{"m:2", "n:0"} ||
            defaultSelection(noCpu, false) != std::vector<std::string>{"m:1", "n:0"} ||
            defaultSelection(laptop, true) != std::vector<std::string>{"l:cpu", "l:gpu", "l:mid"} ||
            !defaultSelection({}, true).empty() || defaultSelection({fan("n:0", "gpu")}, false) != std::vector<std::string>{"n:0"})
            return 403;
        if (!isLaptop({10}, false) || !isLaptop({31}, false) || isLaptop({3}, true) || !isLaptop({2}, true) ||
            isLaptop({}, false) || !isLaptop({}, true) || !isLaptop({3, 9}, false))
            return 403;
        // An explicit choice keeps the detected order and skips fans that are absent now.
        auto chosen = shownFans(desktop, {"n:1", "gone", "m:1"}, true, false);
        if (chosen.size() != 2 || chosen[0].id != "m:1" || chosen[1].id != "n:1" || !shownFans(desktop, {}, true, false).empty() ||
            shownFans(desktop, {}, false, false).size() != 2)
            return 403;
    }
    // 404: LibreHardwareMonitor rows: fans with their duty cycle from the matching Control row,
    // GPU fans by their parent, other rows ignored; merged after a driver's GPU fan without a duplicate.
    {
        std::vector<MonitorRow> rows{
            {L"/lpc/nct6798d/fan/0", L"Fan #1", L"Fan", L"/lpc/nct6798d", 1205, 0},
            {L"/lpc/nct6798d/control/0", L"Fan #1", L"Control", L"/lpc/nct6798d", 40, 0},
            {L"/lpc/nct6798d/fan/1", L"CPU Fan", L"Fan", L"/lpc/nct6798d", 1850, 1},
            {L"/gpu-nvidia/0/fan/1", L"GPU Fan", L"Fan", L"/gpu-nvidia/0", 0, 0},
            {L"/lpc/nct6798d/temperature/0", L"CPU Core", L"Temperature", L"/lpc/nct6798d", 55, 0},
            {L"/lpc/nct6798d/fan/2", L"Fan #3", L"Fan", L"/lpc/nct6798d", NAN, 2},
        };
        auto list = fansFromMonitorRows(rows, "lhm");
        if (list.size() != 4 || list[0].id != "lhm:/lpc/nct6798d/fan/0" || list[0].rpm != 1205 || list[0].percent != 40 ||
            list[0].role != "system" || list[1].role != "cpu" || !std::isnan(list[1].percent) || list[2].role != "gpu" ||
            list[2].rpm != 0 || !std::isnan(list[3].rpm))
            return 404;
        Fan driver;
        driver.id = "nvml:0:0";
        driver.source = "nvml";
        driver.role = "gpu";
        driver.percent = 30;
        auto merged = merge({{driver}}, {list, {}});
        if (merged.size() != 4 || merged[0].label != L"GPU" || merged[1].label != L"System 1" || merged[2].label != L"CPU" ||
            merged[3].label != L"System 2")
            return 404;
        // Only the first monitor with fans is used, so two running monitors do not double the list.
        auto both = merge({}, {{}, list, list});
        if (both.size() != 4 || both[2].label != L"GPU")
            return 404;
    }
    // 405: HWiNFO shared memory: fan readings with their sensor, IDs that stay distinct, and a
    // foreign or truncated block refused without reading past it.
    {
        using namespace fans::hwinfo;
        const DWORD sensorSize = sizeof(Sensor) + 8, readingSize = sizeof(Reading) + 16;
        std::vector<unsigned char> block(sizeof(Header) + 2 * sensorSize + 3 * readingSize);
        Header header{};
        header.signature = Signature;
        header.version = 2;
        header.sensorOffset = sizeof(Header);
        header.sensorSize = sensorSize;
        header.sensorCount = 2;
        header.readingOffset = sizeof(Header) + 2 * sensorSize;
        header.readingSize = readingSize;
        header.readingCount = 3;
        memcpy(block.data(), &header, sizeof header);
        Sensor board{}, card{};
        board.id = 0xF000;
        strcpy(board.nameOriginal, "ASUS ROG STRIX B650E (Nuvoton NCT6799D)");
        card.id = 0xE000;
        card.instance = 1;
        strcpy(card.nameOriginal, "GPU [#0]: NVIDIA GeForce RTX 4070");
        memcpy(block.data() + header.sensorOffset, &board, sizeof board);
        memcpy(block.data() + header.sensorOffset + sensorSize, &card, sizeof card);
        Reading temperature{}, cpu{}, gpu{};
        temperature.type = 1;
        strcpy(temperature.labelOriginal, "CPU");
        temperature.value = 48;
        cpu.type = FanReading;
        cpu.id = 7;
        strcpy(cpu.labelOriginal, "CPU");
        strcpy(cpu.labelUser, "CPU Fan");
        strcpy(cpu.unit, "RPM");
        cpu.value = 1480;
        gpu.type = FanReading;
        gpu.sensorIndex = 1;
        gpu.id = 7;
        strcpy(gpu.labelOriginal, "Fan1");
        gpu.value = 0;
        memcpy(block.data() + header.readingOffset, &temperature, sizeof temperature);
        memcpy(block.data() + header.readingOffset + readingSize, &cpu, sizeof cpu);
        memcpy(block.data() + header.readingOffset + 2 * readingSize, &gpu, sizeof gpu);
        auto list = parse(block.data(), block.size());
        if (list.size() != 2 || list[0].name != L"CPU Fan" || list[0].role != "cpu" || list[0].rpm != 1480 ||
            list[1].role != "gpu" || list[1].rpm != 0 || list[0].id == list[1].id || list[0].source != "hwinfo")
            return 405;
        std::wstring problem;
        if (!parse(block.data(), block.size() - 1, &problem).empty() || problem.empty())
            return 405;
        auto foreign = block;
        foreign[0] = 'X';
        if (!parse(foreign.data(), foreign.size()).empty() || !parse(nullptr, 0).empty())
            return 405;
    }
    // 406: readouts. Grouped thousands, the bar's "1,850 · 2,100", a percentage when only the duty
    // cycle is known, and the accessible name with stopped fans called out.
    {
        Fan cpu, gpu, percent;
        cpu.label = L"CPU";
        cpu.rpm = 1850;
        gpu.label = L"GPU";
        gpu.rpm = 0;
        percent.label = L"System 1";
        percent.percent = 45;
        if (groupDigits(1850, L",") != L"1,850" || groupDigits(999, L",") != L"999" || groupDigits(1234567, L".") != L"1.234.567" ||
            groupDigits(0, L",") != L"0")
            return 406;
        if (compactText({cpu}, L",") != L"1,850 RPM" || compactText({cpu, gpu}, L",") != L"1,850 · 0" ||
            valueText(percent, true, L",") != L"45%" || valueText(Fan{}, true, L",") != L"—")
            return 406;
        if (spokenName({cpu, gpu}, L",") != L"Fans, CPU 1,850 RPM, GPU 0 RPM (stopped)" ||
            spokenName({percent}, L",") != L"Fans, System 1 45 percent")
            return 406;
        std::vector<Fan> labels(5);
        const char *roles[] = {"cpu", "gpu", "system", "gpu", "pump"};
        for (int i = 0; i < 5; i++) labels[size_t(i)].role = roles[i];
        assignLabels(labels);
        if (labels[0].label != L"CPU" || labels[1].label != L"GPU" || labels[2].label != L"System 1" || labels[3].label != L"GPU 2" ||
            labels[4].label != L"Pump" || roleFor(L"AIO Pump", false) != "pump" || roleFor(L"Fan #2", true) != "gpu")
            return 406;
    }
    // 407: profile options: the fans shown, Show RPM and Show labels; anything else is refused.
    {
        auto parsed = profileFrom(R"({"version":1,"widgets":[{"id":"f","type":"fans","surface":"desktop","fansShown":["lenovo:cpu","lhm:/lpc/x/fan/0","lenovo:cpu"],"fanShowRpm":false,"fanShowLabels":false}]})")
                          .widgets.front();
        auto plain = profileFrom(R"({"version":1,"widgets":[{"id":"f","type":"fans","surface":"desktop"}]})").widgets.front();
        if (!parsed.fansChosen || parsed.fansShown != std::vector<std::string>{"lenovo:cpu", "lhm:/lpc/x/fan/0"} || parsed.fanShowRpm ||
            parsed.fanShowLabels || plain.fansChosen || !plain.fanShowRpm || !plain.fanShowLabels)
            return 407;
        for (auto bad : {R"({"version":1,"widgets":[{"id":"f","type":"fans","fansShown":"cpu"}]})",
                         R"({"version":1,"widgets":[{"id":"f","type":"fans","fansShown":[3]}]})",
                         R"({"version":1,"widgets":[{"id":"f","type":"fans","fanShowRpm":"yes"}]})"})
        {
            bool refused = false;
            try { profileFrom(bad); }
            catch (const std::exception &) { refused = true; }
            if (!refused)
                return 407;
        }
    }
    // 408: the probe report Studio reads.
    {
        Snapshot s;
        s.laptop = true;
        Fan f;
        f.id = "lenovo:cpu";
        f.source = "lenovo";
        f.role = "cpu";
        f.label = L"CPU";
        f.rpm = 2300;
        s.fans.push_back(f);
        Provider p;
        p.name = "lenovo";
        p.state = "ok";
        p.fans = 1;
        s.providers.push_back(p);
        auto report = json::parse(probeJson(s));
        if (!report.get("laptop").flag() || report.get("fans").array.size() != 1 ||
            report.get("fans").array[0].get("id").str() != "lenovo:cpu" || report.get("fans").array[0].get("rpm").number != 2300 ||
            report.get("defaults").array.size() != 1 || report.get("providers").array[0].get("state").str() != "ok" ||
            report.object.count("hint"))
            return 408;
        s.fans.clear();
        if (json::parse(probeJson(s)).get("hint").str().find("LibreHardwareMonitor") == std::string::npos)
            return 408;
    }
    return 0;
}

// Draws the Fans widget offscreen with sample fans: the fan ink differs between two rotation
// phases (card and bar), the same phase draws the same pixels, a hidden widget keeps its fans
// upright, and the accessible name lists every fan.
template <class Report> void checkFanRendering(const std::wstring &dir, Report add)
{
    const bool wasGallery = galleryMode;
    const auto savedPhases = fanPhases;
    galleryMode = true;
    IWICImagingFactory *factory = nullptr;
    const bool imaging = SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)));
    auto widget = [](const char *surface) {
        auto doc = json::parse(R"({"version":1,"widgets":[{"id":"fans-check","type":"fans","surface":"desktop"}]})");
        doc["widgets"].array.front()["surface"] = surface;
        return profileFrom(json::dump(doc)).widgets.front();
    };
    // A fresh tile per drawing: render-target resources never carry over between targets.
    auto capture = [&](const Widget &w, int width, int height, std::vector<DWORD> &pixels) {
        Tile t;
        t.screen = 0;
        t.w = w;
        t.rect = {0, 0, width, height};
        return imaging && EdgeChecks::raster(factory, t, 96, width, height, pixels);
    };
    Tile card;
    card.screen = 0;
    card.w = widget("desktop");
    card.rect = {0, 0, 260, 120};
    const auto bar = widget("top");
    std::vector<DWORD> a, b, c, d, e;
    fanPhases.clear();
    bool cardOk = capture(card.w, 260, 120, a);
    fanPhases["sample:cpu"] = .1;
    fanPhases["sample:gpu"] = .13;
    cardOk = cardOk && capture(card.w, 260, 120, b) && a != b;
    fanPhases.clear();
    cardOk = cardOk && capture(card.w, 260, 120, c) && c == a;
    add("fanInkFollowsRotationPhase", cardOk);
    if (cardOk)
        EdgeChecks::writeSample(join(dir, L"fans-card.bmp"), b, 260, 120);
    // A narrow, tall card stacks each fan's text under its icon.
    std::vector<DWORD> tall;
    if (capture(card.w, 200, 170, tall))
        EdgeChecks::writeSample(join(dir, L"fans-tall.bmp"), tall, 200, 170);
    bool barOk = capture(bar, 160, 36, d);
    fanPhases["sample:cpu"] = .1;
    barOk = barOk && capture(bar, 160, 36, e) && d != e;
    add("fanBarIconSpins", barOk);
    if (barOk)
        EdgeChecks::writeSample(join(dir, L"fans-bar.bmp"), e, 160, 36);
    // RPM and labels can be switched off; each changes the drawing.
    auto quiet = card.w;
    quiet.fanShowRpm = false;
    quiet.fanShowLabels = false;
    fanPhases.clear();
    add("fanCardOptionsChangeDrawing", capture(quiet, 260, 120, d) && d != a);
    const auto shown = fansFor(card.w);
    const auto spoken = content(card.w).spoken;
    add("fanAccessibleName", shown.size() == 2 && spoken == fans::spokenName(shown, fans::thousandsSeparator()) &&
                                 spoken.rfind(L"Fans, CPU ", 0) == 0 && spoken.find(L"GPU ") != std::wstring::npos);
    // Outside samples, a widget that may not animate (not visible here) draws its fans upright.
    galleryMode = false;
    fanPhases["sample:cpu"] = .3;
    fans::Fan sample;
    sample.id = "sample:cpu";
    sample.rpm = 2000;
    add("fanStillWhileHidden", fanPhaseFor(card, sample) == 0 && fanBlurFor(card, sample) == 0 && !fanTileSpins(card));
    release(factory);
    fanPhases = savedPhases;
    galleryMode = wasGallery;
}
