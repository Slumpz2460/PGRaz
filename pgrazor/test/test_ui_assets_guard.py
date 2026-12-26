"""Guards for the UI restyle pass: map-icons assets stay intact and HUD/pickers keep their shells."""
from pathlib import Path
import json
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import build  # noqa: E402

MAP_ICONS = ROOT / "assets/map-icons"
TAB_ICONS = {"ic_tab_gbl.png", "ic_tab_purify.png"}
EXPECTED_MAP_ICON_FILES = {
    "NOTICE.txt",
    "auto-evolve.png", "auto-friends.png", "auto-gifts.png", "auto-gym-feed.png",
    "auto-incense.png", "auto-max.png", "auto-raid.png", "auto-rocket.png",
    "auto-shiny-scan.png", "auto-showcase.png", "auto-shundo.png", "auto-tour.png",
    "auto-trade.png",
    "bar_seg_1.png", "bar_seg_2.png", "bar_seg_3.png",
    "berry-701.png", "berry-703.png", "berry-705.png", "berry-706.png", "berry-707.png",
    "gym-automation.png", "gym.png", "ic_tab_gbl.png", "ic_tab_purify.png",
    "pokemon-names.json", "provenance.json",
    "raid-active.png", "raid-legendary.png", "raid-mega-active.png", "raid-normal.png",
    "raid-primal-active.png", "raid-primal.png", "raid-rare.png", "raid-shadow-active.png",
    "raid-shadow.png", "raid-ultra.png", "routes.png", "stop.png",
    "team-blue.png", "team-red.png", "team-yellow.png",
    "type-1.png", "type-2.png", "type-3.png", "type-4.png", "type-5.png", "type-6.png",
    "type-7.png", "type-8.png", "type-9.png", "type-10.png", "type-11.png", "type-12.png",
    "type-13.png", "type-14.png", "type-15.png", "type-16.png", "type-17.png", "type-18.png",
    "vgp-connected.png", "vgp-disconnected.png",
}


class UiAssetPreservationTests(unittest.TestCase):
    def test_map_icons_file_list_and_count_did_not_drop(self):
        self.assertEqual(len(EXPECTED_MAP_ICON_FILES), 63, "baseline map-icon manifest")
        actual = {p.name for p in MAP_ICONS.iterdir() if p.is_file()}
        self.assertEqual(actual, EXPECTED_MAP_ICON_FILES,
                         "assets/map-icons must keep every file and exact name")
        nested = ROOT / "src/main/assets/map-icons"
        if nested.exists():
            self.assertEqual({p.name for p in nested.iterdir() if p.is_file()}, EXPECTED_MAP_ICON_FILES)
        for name in sorted(actual):
            path = MAP_ICONS / name
            self.assertFalse(path.is_symlink(), name + " must not be a symlink")
            self.assertGreater(path.stat().st_size, 0, name + " must not be empty")
        # ic_tab_gbl.png is a pre-existing WebP payload under a .png name; keep it byte-identical
        # instead of re-encoding, so no image-format assertion is made here.
        json.loads((MAP_ICONS / "pokemon-names.json").read_text(encoding="utf-8"))
        json.loads((MAP_ICONS / "provenance.json").read_text(encoding="utf-8"))

    def test_team_leader_asset_is_the_uploaded_artwork_not_a_placeholder(self):
        import hashlib
        asset = ROOT / "assets/team-leader.png"
        self.assertTrue(asset.is_file() and not asset.is_symlink())
        self.assertGreater(asset.stat().st_size, 100_000)
        self.assertEqual(hashlib.sha256(asset.read_bytes()).hexdigest(),
                         "47bc0ae4eb283b1e412c3fc51b738490c42926a486ce364050c1dd9b64a4cd03")
        packaged = build.team_leader_asset()
        self.assertEqual(packaged.resolve(), asset.resolve())

    def test_packaging_includes_every_map_icon_png_and_name_table(self):
        packaged = build.map_icon_assets()
        expected_pngs = {p.name for p in MAP_ICONS.iterdir() if p.is_file() and p.suffix == ".png"}
        self.assertEqual(set(packaged), expected_pngs | {"pokemon-names.json"})
        self.assertEqual(len(expected_pngs), 60)
        self.assertTrue(TAB_ICONS.issubset(expected_pngs), "tab icon assets must be packaged")

    def test_automation_and_submenu_icon_lookups_resolve(self):
        panel = (ROOT / "src/dev/pgrazor/AutomationPanel.java").read_text(encoding="utf-8")
        icons = set(re.findall(r'task\(ui, group, holder, recolor, "([^"]+)"', panel))
        self.assertGreaterEqual(len(icons), 12)
        self.assertTrue(TAB_ICONS.issubset(icons), "Automation tab must still use both tab icons")
        # auto-dailies.png was already absent before this UI pass; AutomationPanel falls back to
        # the MenuIcon lightning glyph for it. Do not swap or fabricate an asset in this pass.
        preexisting_fallback = {"auto-dailies.png"}
        for icon in icons:
            if icon == "team-leader.png":
                self.assertTrue((ROOT / "assets/team-leader.png").is_file())
            elif icon not in preexisting_fallback:
                self.assertIn(icon, EXPECTED_MAP_ICON_FILES, "Automation icon missing: " + icon)
        # GBL type badges, bar segments and the routes icon are loaded from map-icons by name.
        gbl = (ROOT / "src/dev/pgrazor/GblOverlay.java").read_text(encoding="utf-8")
        self.assertIn('"type-" + id + ".png"', gbl)
        self.assertTrue({"bar_seg_1.png", "bar_seg_2.png", "bar_seg_3.png"}.issubset(EXPECTED_MAP_ICON_FILES))
        menu = (ROOT / "src/dev/pgrazor/MenuIcon.java").read_text(encoding="utf-8")
        self.assertIn("pgrazor/map-icons/routes.png", menu)


class UiShellContractTests(unittest.TestCase):
    def source(self, name):
        return (ROOT / "src/dev/pgrazor" / name).read_text(encoding="utf-8")

    def test_hud_pills_are_detached_from_quick_menu(self):
        menu = self.source("QuickMenu.java")
        for forbidden in ("Cooldown", "GblOverlay", "HudStatsOverlay", "cooldownTimer"):
            self.assertNotIn(forbidden, menu, "QuickMenu must not host HUD chrome: " + forbidden)
        pad = self.source("Pad.java")
        self.assertIn("overlays.addView(cooldownTimer", pad)
        self.assertIn("overlays.addView(gblOverlay", pad)
        self.assertIn("overlays.addView(hudStatsOverlay", pad)

    def test_settings_hub_structure_and_footer(self):
        panel = self.source("SettingsPanel.java")
        for marker in ('homeGroup("Play")', 'homeGroup("Automation")', 'homeGroup("App")',
                       'Search settings', 'Join our Discord', 'footerRule', 'SheetPicker.show'):
            self.assertIn(marker, panel)
        self.assertNotIn("setSingleChoiceItems", panel)

    def test_gbl_uses_searchable_bottom_sheets_not_native_spinners(self):
        gbl = self.source("GblActionBridge.java")
        self.assertNotIn("Spinner", gbl)
        self.assertNotIn("ArrayAdapter", gbl)
        self.assertIn("SheetPicker.show", gbl)
        for title in ('"League / cup"', '"Party / team slot"', '"Schedule day"', '"Schedule set"', '"Mode"'):
            self.assertIn(title, gbl)
        self.assertIn("SESSION · W/L", gbl)

    def test_route_pickers_use_searchable_bottom_sheets(self):
        routes = self.source("GpxRouteDialog.java")
        self.assertIn('SheetPicker.show(activity, "Choose a route', routes)
        self.assertIn('SheetPicker.show(activity, "Saved routes', routes)

    def test_quick_menu_rows_reject_white_or_light_backgrounds(self):
        menu = self.source("QuickMenu.java")
        # No opaque white or near-white fills anywhere in the quick menu: rows, headers and
        # containers must sit on the dark translucent surface without light bleed-through.
        self.assertNotIn("0xffffffff", menu, "QuickMenu must not use opaque white")
        self.assertNotIn("Color.WHITE", menu, "QuickMenu must not use Color.WHITE")
        # Text-only palette entry QM_INK is the sole light literal; it is never used as a fill.
        self.assertIn("private static final int QM_INK = 0xffeef2f5;", menu)
        for line in menu.splitlines():
            if "QM_INK =" in line:
                continue
            for value in re.findall(r"0x([0-9a-fA-F]{8})", line):
                argb = int(value, 16)
                alpha = (argb >> 24) & 0xFF
                red, green, blue = (argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF
                if alpha >= 0x80 and red >= 0xC0 and green >= 0xC0 and blue >= 0xC0:
                    self.fail("QuickMenu has a light background color: 0x" + value)
        # One dark translucent slate container (#1B2026 @ 0xE6) with 1 dp #2E3742 dividers.
        self.assertIn("private static final int QM_SURFACE = 0xe61b2026;", menu)
        self.assertIn("private static final int QM_BORDER = 0xff2e3742;", menu)
        self.assertIn("d.setColor(QM_BORDER);", menu)
        self.assertIn("SettingsUi.rounded(activity,QM_SURFACE,Theme.RADIUS_CARD)", menu)
        # Rows and collapsed section headers use transparent dark surfaces, not white fills.
        self.assertIn("SettingsUi.rounded(activity, android.graphics.Color.TRANSPARENT", menu)
        self.assertIn("expanded?QM_ACCENT_SOFT:android.graphics.Color.TRANSPARENT", menu)
        self.assertNotIn("SettingsUi.rounded(activity, 0xffffffff", menu)

    def test_quick_menu_has_six_fixed_sections_and_return_to_tabs(self):
        categories = self.source("QuickMenuCategories.java")
        for section in ("MOVEMENT", "CATCHING", "AUTOMATION", "EVENTS_GIFTING", "OVERLAY_HUD", "SYSTEM"):
            self.assertIn(section, categories)
        self.assertIn("COUNT = 6", categories)
        self.assertIn('"qm_return_to_tabs"', self.source("Theme.java"))
        self.assertIn('I18n.t("qm_return_to_tabs")', self.source("SettingsPanel.java"))
        self.assertIn('I18n.t("qm_return_to_tabs")', self.source("SheetPicker.java"))


if __name__ == "__main__":
    unittest.main()
