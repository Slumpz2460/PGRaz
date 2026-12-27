"""Device-free checks for the 25-locale UI catalog, fallbacks and localization wiring."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_control_java import java_tools

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'src/dev/pgrazor'

SUPPORTED = (
    'en', 'es', 'fr', 'ar', 'pt-BR', 'ru', 'zh', 'ja', 'de', 'ko', 'it', 'tr',
    'id', 'nl', 'sv', 'nb', 'da', 'el', 'th', 'vi', 'fa', 'pl', 'uk', 'he', 'ms',
)
DATA_CLASSES = {
    'en': 'I18nDataEn.java', 'es': 'I18nDataEs.java', 'fr': 'I18nDataFr.java',
    'ar': 'I18nDataAr.java', 'pt-BR': 'I18nDataPtBr.java', 'ru': 'I18nDataRu.java',
    'zh': 'I18nDataZh.java', 'ja': 'I18nDataJa.java', 'de': 'I18nDataDe.java',
    'ko': 'I18nDataKo.java', 'it': 'I18nDataIt.java', 'tr': 'I18nDataTr.java',
    'id': 'I18nDataId.java', 'nl': 'I18nDataNl.java', 'sv': 'I18nDataSv.java',
    'nb': 'I18nDataNb.java', 'da': 'I18nDataDa.java', 'el': 'I18nDataEl.java',
    'th': 'I18nDataTh.java', 'vi': 'I18nDataVi.java', 'fa': 'I18nDataFa.java',
    'pl': 'I18nDataPl.java', 'uk': 'I18nDataUk.java', 'he': 'I18nDataHe.java',
    'ms': 'I18nDataMs.java',
}
ENTRY = re.compile(r'^\s*"((?:[^"\\]|\\.)+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,?\s*$', re.M)
CHUNK = re.compile(r'private static String\[\] \w+\(\) \{ return new String\[\]\{(.*?)\n    \}; \}', re.S)
FORMAT = re.compile(r'%(?:(\d+)\$)?([-#+ 0,(<]*)(\d*)(?:\.(\d+))?([a-zA-Z%])')
NEW_KEYS = ('qm_section_movement', 'qm_section_catching', 'qm_section_automation',
            'qm_section_events_gifting', 'qm_section_overlay_hud', 'qm_section_system',
            'qm_return_to_tabs', 'qm_entry_hud')
GBL_KEYS = ('gbl_overlay_title', 'gbl_auto_battle', 'gbl_shield_policy', 'gbl_pause',
            'gbl_tanking', 'gbl_matchup_card', 'gbl_collapse_overlay', 'gbl_expand_overlay',
            'gbl_hide_overlay', 'gbl_show_details', 'gbl_hide_details', 'gbl_tab_prefix',
            'gbl_overlay_desc', 'league_cup_picker', 'gbl_card_foe', 'gbl_card_you',
            'gbl_card_fast', 'gbl_card_pred', 'gbl_card_hint', 'gbl_card_charge_ready',
            'gbl_card_catch_swap', 'gbl_card_building', 'gbl_matchup_desc',
            'gbl_matchup_unavailable', 'team_leader_training_title', 'team_leader_enable',
            'team_leader_target', 'team_leader_leader', 'team_leader_progress')
# Literal, neutral terms that must be translated in every non-English locale (no drift).
LOCKED_TERMS = ('league_cup_picker', 'team_leader_training_title', 'gbl_auto_battle',
                'gbl_matchup_card', 'gbl_card_foe', 'gbl_card_you')
# Anti-drift lock on core neutral UI verbs: English must stay literal and stable.
LOCKED_ENGLISH = {'start': 'Start', 'stop': 'Stop', 'reset': 'Reset',
                  'cancel': 'Cancel', 'retry': 'Retry', 'close': 'Close'}
# Slang/idiom markers that must never enter a locale table for locked terms.
FORBIDDEN_MARKERS = ('gonna', 'wanna', 'ain\'t', 'yeah', 'dude', 'bro', 'kinda',
                     'sorta', 'lol', 'omg', 'no cap', 'sus ')


def java_unescape(value):
    return re.sub(r'\\(u[0-9a-fA-F]{4}|["\\/bfnrt])', lambda m: (
        chr(int(m.group(1)[1:], 16)) if m.group(1)[0] == 'u'
        else {'"': '"', '\\': '\\', '/': '/', 'b': '\b', 'f': '\f', 'n': '\n', 'r': '\r', 't': '\t'}[m.group(1)]
    ), value).encode('utf-16', 'surrogatepass').decode('utf-16')


def tables():
    found = {}
    for tag in SUPPORTED:
        path = SRC / DATA_CLASSES[tag]
        if not path.is_file():
            raise AssertionError('missing locale data class: ' + path.name)
        text = path.read_text(encoding='utf-8')
        table = {}
        for body in CHUNK.findall(text):
            for key, value in ENTRY.findall(body):
                if key in table:
                    raise AssertionError(path.name + ' duplicates key ' + key)
                table[key] = java_unescape(value)
        if not table:
            raise AssertionError(path.name + ' has no entries')
        found[tag] = table
    return found


def format_kinds(value):
    return [kind for *_, kind in FORMAT.findall(value) if kind != '%']


class I18nSourceTests(unittest.TestCase):
    def test_all_25_locales_cover_every_english_key(self):
        catalog = tables()
        self.assertEqual(set(catalog), set(SUPPORTED))
        self.assertGreater(len(catalog['en']), 3000)
        for tag in SUPPORTED:
            self.assertEqual(sorted(set(catalog['en']) - set(catalog[tag])), [],
                             tag + ' is missing keys')
            self.assertEqual(sorted(set(catalog[tag]) - set(catalog['en'])), [],
                             tag + ' has unknown keys')
            for key, value in catalog[tag].items():
                self.assertTrue(value.strip(), tag + '.' + key + ' is empty')
        for tag in SUPPORTED:
            for key in NEW_KEYS + GBL_KEYS:
                self.assertIn(key, catalog[tag], tag + ' lacks new key ' + key)
        # Non-English tables differ from English for the quick-menu section labels.
        for tag in ('de', 'ru', 'ja', 'ar', 'pt-BR', 'zh'):
            self.assertNotEqual(catalog[tag]['qm_return_to_tabs'], catalog['en']['qm_return_to_tabs'], tag)

    def test_gbl_and_team_leader_terms_are_locked_in_all_locales(self):
        catalog = tables()
        for key, expected in LOCKED_ENGLISH.items():
            self.assertEqual(catalog['en'].get(key), expected, 'English drift on ' + key)
        for tag in SUPPORTED:
            if tag == 'en':
                continue
            for key in LOCKED_TERMS:
                value = catalog[tag][key]
                self.assertNotEqual(value, catalog['en'][key],
                                    tag + '.' + key + ' is untranslated')
                lower = value.lower()
                for marker in FORBIDDEN_MARKERS:
                    self.assertNotIn(marker, lower, tag + '.' + key + ' contains slang ' + marker)

    def test_gbl_and_team_leader_wiring(self):
        overlay = (SRC / 'GblOverlay.java').read_text(encoding='utf-8')
        for key in GBL_KEYS:
            if key.startswith(('gbl_', 'league_cup')):
                self.assertIn('"' + key + '"', overlay + (SRC / 'GblActionBridge.java').read_text(encoding='utf-8'),
                              'GBL UI missing localized key ' + key)
        bridge = (SRC / 'GblActionBridge.java').read_text(encoding='utf-8')
        self.assertIn('AUTO (rotation)', bridge)
        dialog = (SRC / 'TeamLeaderTrainDialog.java').read_text(encoding='utf-8')
        for key in ('team_leader_training_title', 'team_leader_enable', 'team_leader_target',
                    'team_leader_leader'):
            self.assertIn('I18n.t("' + key + '")', dialog)
        for path in (SRC / 'TeamLeaderTrainDialog.java', SRC / 'TeamLeaderTrain.java',
                     SRC / 'TeamLeaderTrainPolicy.java', SRC / 'SettingsPanel.java',
                     SRC / 'GblActionBridge.java', SRC / 'GblOverlay.java'):
            self.assertNotIn('Team Leader VNext Training', path.read_text(encoding='utf-8'), path.name)

    def test_format_placeholders_match_english(self):
        catalog = tables()
        for tag in SUPPORTED:
            if tag == 'en':
                continue
            for key, english in catalog['en'].items():
                self.assertEqual(format_kinds(catalog[tag][key]), format_kinds(english),
                                 tag + '.' + key + ' placeholders differ')

    def test_locale_data_is_ascii_only_for_windows_builds(self):
        for tag in SUPPORTED:
            raw = (SRC / DATA_CLASSES[tag]).read_bytes()
            self.assertTrue(all(byte < 128 for byte in raw), tag + ' is not ASCII-only')

    def test_quick_menu_sections_and_labels_are_localized(self):
        menu = (SRC / 'QuickMenu.java').read_text(encoding='utf-8')
        for key in ('qm_entry_map', 'qm_entry_walk_speed', 'qm_entry_events', 'qm_entry_gifts',
                    'qm_entry_automation', 'qm_entry_shiny_only', 'qm_entry_teleport',
                    'qm_entry_hide', 'qm_entry_pip', 'qm_entry_hud', 'qm_entry_accounts',
                    'qm_entry_auto_throw', 'qm_entry_transfer', 'qm_entry_map_tap',
                    'qm_row_settings'):
            self.assertIn('"' + key + '"', menu, 'QuickMenu missing localized key ' + key)
        self.assertIn('I18n.t(QuickMenuCategories.labelKey(category))', menu)
        self.assertIn('I18n.isRtl(I18n.activeTag())', menu)
        self.assertIn('View.LAYOUT_DIRECTION_RTL', menu)
        categories = (SRC / 'QuickMenuCategories.java').read_text(encoding='utf-8')
        for key in NEW_KEYS[:6]:
            self.assertIn('"' + key + '"', categories)

    def test_leftover_strings_are_externalized(self):
        stats = (SRC / 'SessionStatsCard.java').read_text(encoding='utf-8')
        for key in ('stats_title', 'stats_collecting', 'stats_waiting_game',
                    'stats_summary_last_hour', 'stats_label_pokestops'):
            self.assertIn('"' + key + '"', stats)
        self.assertNotIn('"Collecting…"', stats)
        auto = (SRC / 'AutomationPanel.java').read_text(encoding='utf-8')
        for key in ('task_ez_dailies', 'task_shiny_sniper', 'task_pokestop_tour'):
            self.assertIn('"' + key, auto)
        self.assertIn('I18n.t("task_shiny_sniper")', (SRC / 'ShundoSniper.java').read_text(encoding='utf-8'))
        self.assertIn('I18n.t("task_ez_dailies")', (SRC / 'EzDailiesDialog.java').read_text(encoding='utf-8'))
        self.assertIn('I18n.t("task_pokestop_tour")', (SRC / 'StampRallyDialog.java').read_text(encoding='utf-8'))

    def test_language_setting_validation_and_selector(self):
        control = (SRC / 'Control.java').read_text(encoding='utf-8')
        self.assertIn('private static volatile String uiLanguage=I18n.AUTO;', control)
        self.assertIn('uiLanguage=I18n.normalizeTag(p.getProperty(I18n.SETTING_KEY,I18n.AUTO));', control)
        self.assertIn('p.setProperty(I18n.SETTING_KEY,I18n.normalizeTag(uiLanguage));', control)
        self.assertIn('if(!incoming.containsKey(I18n.SETTING_KEY))merged.setProperty(I18n.SETTING_KEY,I18n.AUTO);', control)
        rules = (SRC / 'SettingsBackupRules.java').read_text(encoding='utf-8')
        self.assertIn('ui_language', re.search(r'SETTINGS=\((.*?)\);', rules, re.S).group(1))
        self.assertIn('Arrays.asList(I18n.UI_LANGUAGE_VALUES).contains(value)', rules)
        panel = (SRC / 'SettingsPanel.java').read_text(encoding='utf-8')
        self.assertIn('buildLanguagePage()', panel)
        self.assertIn('Control.setUiLanguage(tag)', panel)
        self.assertIn('I18n.isRtl(I18n.activeTag())', panel)


class I18nJvmTests(unittest.TestCase):
    def test_normalization_fallback_and_formatting_on_jvm(self):
        compiler, runtime = java_tools()
        source = r'''package dev.pgrazor;
import java.util.Locale;
public final class I18nCheck {
    private static void eq(String actual, String expected, String label) {
        if (!expected.equals(actual)) throw new AssertionError(label + ": " + actual + " != " + expected);
    }
    public static void main(String[] args) {
        eq(I18n.normalizeTag(null), "auto", "null");
        eq(I18n.normalizeTag("pt"), "pt-BR", "pt");
        eq(I18n.normalizeTag("pt_BR"), "pt-BR", "pt_BR");
        eq(I18n.normalizeTag("zh-CN"), "zh", "zh-CN");
        eq(I18n.normalizeTag("in"), "id", "in");
        eq(I18n.normalizeTag("iw"), "he", "iw");
        eq(I18n.normalizeTag("no"), "nb", "no");
        eq(I18n.normalizeTag("zz"), "en", "unknown");
        for (String tag : I18n.SUPPORTED) {
            eq(I18n.normalizeTag(tag), tag, "supported " + tag);
            String text = I18n.t(tag, Locale.US, "qm_return_to_tabs");
            if (text == null || text.trim().isEmpty() || text.equals("qm_return_to_tabs"))
                throw new AssertionError("missing translation: " + tag);
        }
        eq(I18n.t("xx", Locale.US, "cancel"), "Cancel", "fallback to English");
        eq(I18n.t("en", Locale.US, "unknown.key"), "unknown.key", "missing key returns key");
        if (!I18n.isRtl("ar") || !I18n.isRtl("he") || !I18n.isRtl("fa") || I18n.isRtl("en"))
            throw new AssertionError("RTL detection");
        eq(I18n.t("de", Locale.US, "cancel"), "Abbrechen", "de cancel");
        eq(I18n.t("ja", Locale.US, "cancel"), "キャンセル", "ja cancel");
        System.out.println("PASS i18n catalog");
    }
}
'''
        data_sources = [SRC / DATA_CLASSES[tag] for tag in SUPPORTED]
        with tempfile.TemporaryDirectory(prefix='pgrazor-i18n-') as work:
            check = Path(work) / 'I18nCheck.java'
            check.write_text(source, encoding='utf-8')
            compiled = subprocess.run(
                [str(compiler), '-source', '8', '-target', '8', '-encoding', 'UTF-8', '-d', work,
                 str(SRC / 'I18n.java'), *map(str, data_sources), str(check)],
                capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=120)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            result = subprocess.run([str(runtime), '-cp', work, 'dev.pgrazor.I18nCheck'],
                                    capture_output=True, text=True, encoding='utf-8', errors='replace', timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS i18n catalog', result.stdout)


if __name__ == '__main__':
    unittest.main()
