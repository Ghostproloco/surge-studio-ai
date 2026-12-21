// Atajos globales frente a campos de texto (1.0.1): Ctrl+Z escribiendo es del texto; Ctrl+Alt+Z del proyecto.
#include "test_framework.h"
#include "ui/shortcut_policy.h"

using namespace surge::ui;

namespace {
KeyState ks(bool text, bool ctrl, bool shift, bool alt, bool z, bool y) { return KeyState{text, ctrl, shift, alt, z, y}; }
}  // namespace

TEST(atajos_ctrl_z_sin_texto_deshace_el_proyecto) {
    CHECK(historyShortcut(ks(false, true, false, false, true, false)) == HistoryAction::Undo);
    CHECK(historyShortcut(ks(false, true, false, false, false, true)) == HistoryAction::Redo);
    CHECK(historyShortcut(ks(false, true, true, false, true, false)) == HistoryAction::Redo);
}

TEST(atajos_ctrl_z_escribiendo_es_del_texto) {
    CHECK(historyShortcut(ks(true, true, false, false, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, true, false, false, false, true)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, true, true, false, true, false)) == HistoryAction::None);
}

TEST(atajos_ctrl_alt_z_deshace_siempre_el_proyecto) {
    for (bool text : {false, true}) {
        CHECK(historyShortcut(ks(text, true, false, true, true, false)) == HistoryAction::Undo);
        CHECK(historyShortcut(ks(text, true, false, true, false, true)) == HistoryAction::Redo);
        CHECK(historyShortcut(ks(text, true, true, true, true, false)) == HistoryAction::Redo);
    }
}

TEST(atajos_sin_ctrl_no_hacen_nada) {
    CHECK(historyShortcut(ks(false, false, false, false, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(false, false, false, true, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, false, true, true, false, true)) == HistoryAction::None);
}

TEST(atajos_guardar) {
    CHECK(saveShortcut(true, false, false, true));
    CHECK(!saveShortcut(true, true, false, true));   // Ctrl+Mayus+S: no
    CHECK(!saveShortcut(true, false, true, true));   // Ctrl+Alt+S (AltGr): no
    CHECK(!saveShortcut(false, false, false, true));
}
