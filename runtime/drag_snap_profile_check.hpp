#pragma once

inline bool checkDragSnapProfileSettings()
{
    const auto original = json::parse(R"({"version":1,"widgets":[{"id":"c","type":"clock","surface":"desktop"}]})");
    auto read = [&](const Value &settings) {
        auto doc = original;
        doc["dragSnap"] = settings;
        doc["widgets"].array.front()["positionReference"] = "screen";
        return profileFrom(json::dump(doc));
    };
    const auto old = profileFrom(json::dump(original));
    if (!old.dragSnap.enabled || !old.dragSnap.edges || !old.dragSnap.centers || old.dragSnap.reference != "work" ||
        old.dragSnap.paddings != std::vector<int>{16,32} || old.widgets.front().positionReference != "work" ||
        old.doc.object.count("dragSnap")) return false;

    const auto custom = read(json::parse(R"({"enabled":false,"edges":false,"centers":true,"reference":"screen","paddings":[32,12,32]})"));
    if (custom.dragSnap.enabled || custom.dragSnap.edges || !custom.dragSnap.centers || custom.dragSnap.reference != "screen" ||
        custom.dragSnap.paddings != std::vector<int>{12,32} || custom.widgets.front().positionReference != "screen" ||
        !read(json::parse(R"({"paddings":[]})")).dragSnap.paddings.empty()) return false;

    for (auto invalid : {"null", R"({"centers":1})", R"({"reference":"window"})", R"({"paddings":false})",
                         R"({"paddings":[0]})", R"({"paddings":[8193]})", R"({"paddings":[1.5]})",
                         R"({"paddings":["8"]})", R"({"paddings":[1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17]})"})
    {
        try { read(json::parse(invalid)); }
        catch (const std::runtime_error &) { continue; }
        return false;
    }
    // Desktop widgets measure from the work area before Desktop Studio's own bars, so reserving the
    // bar edges (which shrinks the live work area) never moves them.
    {
        Display d{};
        d.monitor = {0, 0, 2560, 1600};
        d.sizingWork = {0, 0, 2560, 1552};
        d.work = {0, 48, 2560, 1540};
        if (!EqualRect(&freePlacementArea("work", d), &d.sizingWork) || !EqualRect(&freePlacementArea("screen", d), &d.monitor))
            return false;
        d.sizingWork = {};
        if (!EqualRect(&freePlacementArea("work", d), &d.work)) return false;
    }
    auto badWidget = original;
    badWidget["widgets"].array.front()["positionReference"] = "invalid";
    try { profileFrom(json::dump(badWidget)); }
    catch (const std::runtime_error &) { return true; }
    return false;
}
