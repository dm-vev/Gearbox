// Additional boundary cases for TestStage0ImeUi.
#pragma once

bool TestImePolish() noexcept
{
    using K = PhysicalKeyCode;
    ImeRouter ime;
    Utf8LineEditor editor;
    SystemClipboard clipboard;
    (void)ime.ProcessKeyAt(K::A, true, 0U);
    const bool first = !ime.PollRepeat(349).m_isRepeat && ime.PollRepeat(361).m_isRepeat &&
                       ime.PollRepeat(435).m_isRepeat && !ime.PollRepeat(435).m_isRepeat;
    (void)ime.ProcessKeyAt(K::A, false, 440);
    (void)TapKey(ime, K::Alt, 450);
    const auto alt = ime.ProcessKeyAt(K::W, true, 500);
    const auto repeat = ime.PollRepeat(850);
    (void)ime.ProcessKeyAt(K::W, false, 900);
    if (!Expect(first && alt.m_codepoint == U'1' && repeat.m_codepoint == U'1' &&
                    !ime.IsAltPending(),
                "Time zero, repeat phase and sticky Alt"))
        return false;
    (void)ime.ProcessKeyAt(K::Space, true, 1000);
    (void)ime.ProcessKeyAt(K::Sym, true, 1100);
    if (!Expect(!ime.PollRepeat(1400).m_layoutToggled && ime.LocaleBadge() == "EN",
                "A repeat cannot trigger a layout chord"))
        return false;
    (void)TapKey(ime, K::Space, 1500);
    (void)ime.ProcessKey(K::Sym, true);
    (void)ime.ProcessKey(K::Sym, false);
    if (!Expect(!ime.IsSymPending() && TapKey(ime, K::Q, 1600).m_codepoint == U'й',
                "Duplicate modifier down after a chord"))
        return false;
    (void)TapKey(ime, K::ShiftLeft, 1700);
    (void)TapKey(ime, K::ShiftRight, 1750);
    if (!Expect(ime.IsShiftLocked() && TapKey(ime, K::Q, 1800).m_codepoint == U'Й' &&
                    TapKey(ime, K::Backspace, 1900).m_editAction == ImeEditAction::Backspace &&
                    !TapKey(ime, K::TrackballLeft, 2000).m_extendSelection,
                "CapsLock affects letters without selecting or deleting forward"))
        return false;
    ime.Reset();
    std::array<char, 255U> full{};
    full.fill('a');
    editor.SetText({full.data(), full.size()});
    editor.SelectAll();
    (void)clipboard.Copy("original", 1U);
    (void)TapKey(ime, K::Sym, 2100);
    if (!Expect(!ImeRouter::ApplyToEditor(TapKey(ime, K::X, 2150), editor, clipboard, 2200) &&
                    editor.Length() == full.size() && clipboard.Paste(2201) == "original",
                "Oversize Cut leaves field and clipboard intact"))
        return false;
    editor.SetSelection(1, 2);
    return Expect(!editor.InsertUtf8("ю") && editor.SelectedText() == "a" &&
                      editor.Length() == full.size(),
                  "Failed UTF-8 replacement preserves selection");
}

bool TestGesturePolish() noexcept
{
    using P = TouchPhase;
    using G = UiGestureKind;
    UiGestureRouter router;
    const auto& tree = DesktopShell::LastUiTree();
    auto feed = [&](P phase, std::int16_t y, std::uint64_t ms)
    { return router.FeedTouch(MakeTouch(phase, 140, y, ms), tree).m_kind; };
    feed(P::Began, 100, 0);
    if (!Expect(feed(P::Ended, 107, 80) == G::Tap, "Inclusive tap slop"))
        return false;
    feed(P::Began, 100, 300);
    if (!Expect(feed(P::Ended, 75, 350) == G::SwipeUp, "Sparse swipe without Move"))
        return false;
    feed(P::Began, 120, 400);
    feed(P::Moved, 60, 420);
    feed(P::Ended, 60, 700);
    if (!Expect(!router.IsCoasting(), "Stale velocity after pause"))
        return false;
    feed(P::Began, 120, 800);
    (void)router.FeedTouch({}, tree);
    if (!Expect(router.Tick(1500, tree).m_kind == G::None, "Empty frame cancels hold"))
        return false;
    feed(P::Began, 120, 1600);
    auto multi = MakeTouch(P::Moved, 140, 120, 1610);
    multi.contact_count = 2;
    (void)router.FeedTouch(multi, tree);
    if (!Expect(feed(P::Ended, 120, 1650) == G::None, "Multi-touch cancels tap"))
        return false;
    feed(P::Began, 160, 1700);
    feed(P::Moved, 120, 1730);
    feed(P::Ended, 120, 1740);
    auto slow = router;
    int distance = 0;
    for (unsigned ms = 1741U; ms <= 1804U; ++ms)
        distance += router.Tick(ms, tree).m_deltaY;
    if (!Expect(distance < 0 && slow.Tick(1804, tree).m_deltaY == distance,
                "Momentum independent of tick frequency"))
        return false;
    TouchGestureRecognizer rec;
    (void)rec.Update({true, 110, 120, 1850});
    (void)rec.Update({true, 110, 137, 1860});
    return Expect(rec.Update({false, 110, 137, 1900}).kind == TouchGestureKind::Tap,
                  "No dead zone just below drag threshold");
}
