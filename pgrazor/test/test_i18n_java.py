"""Device-free checks for the PGRazor i18n catalog, locale resolution and ui_language settings."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
I18N = ROOT / 'src/dev/pgrazor/I18n.java'
SETTINGS = ROOT / 'src/dev/pgrazor/SettingsBackupRules.java'
CONTROL = ROOT / 'src/dev/pgrazor/Control.java'
BACKUP = ROOT / 'src/dev/pgrazor/SettingsBackup.java'

FORMAT = re.compile(r'%(?:(\d+)\$)?([-#+ 0,(<]*)(\d*)(?:\.(\d+))?([a-zA-Z%])')
ENTRY = re.compile(r'^\s*"([^"]+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,?\s*$', re.M)


def java_sources():
    return {
        'Control.java': CONTROL.read_text(encoding='utf-8'),
        'SettingsBackupRules.java': SETTINGS.read_text(encoding='utf-8'),
        'SettingsBackup.java': BACKUP.read_text(encoding='utf-8'),
    }


def tables():
    """The EN, PT_BR, RU and ZH tables parsed directly from I18n.java (split into chunk methods)."""
    text = I18N.read_text(encoding='utf-8')
    found = {}
    for name, prefix in (('EN', 'en'), ('PT_BR', 'pt'), ('RU', 'ru'), ('ZH', 'zh')):
        start = text.index(f'static final Map<String, String> {name} = table(')
        end = text.index(');', start)
        parts = re.findall(rf'{prefix}Part\d+\(\)', text[start:end])
        if not parts:
            raise AssertionError(f'{name} table has no chunk methods')
        table = {}
        for part in parts:
            method = re.search(rf'private static String\[\] {re.escape(part[:-2])}\(\) \{{ return new String\[\]\{{(.*?)\n    \}}; \}}',
                               text, re.S)
            if not method:
                raise AssertionError(f'{name} table chunk missing: {part}')
            table.update({key: value for key, value in ENTRY.findall(method.group(1))})
        found[name] = table
    return found


def format_kinds(value):
    kinds = []
    for _, _, _, _, kind in FORMAT.findall(value):
        if kind == '%':
            continue
        kinds.append(kind)
    return kinds


class I18nSourceTests(unittest.TestCase):
    def test_every_locale_has_every_english_key(self):
        catalog = tables()
        self.assertGreater(len(catalog['EN']), 50)
        for name in ('PT_BR', 'RU', 'ZH'):
            missing = sorted(set(catalog['EN']) - set(catalog[name]))
            self.assertEqual(missing, [], f'{name} is missing keys')
            extra = sorted(set(catalog[name]) - set(catalog['EN']))
            self.assertEqual(extra, [], f'{name} has keys not in EN')
        for name, table in catalog.items():
            for key, value in table.items():
                self.assertTrue(value.strip(), f'{name}.{key} is empty')

    def test_format_placeholders_match_english(self):
        catalog = tables()
        for name in ('PT_BR', 'RU', 'ZH'):
            for key, english in catalog['EN'].items():
                translated = catalog[name][key]
                self.assertEqual(
                    format_kinds(translated), format_kinds(english),
                    f'{name}.{key} placeholders differ: {translated!r} vs {english!r}')

    def test_required_api_and_fallback_contract(self):
        text = I18N.read_text(encoding='utf-8')
        for signature in (
            'public static String normalizeTag(String raw)',
            'public static String detectInitialLocale(Locale deviceLocale)',
            'public static String resolveActiveLocale(String persistedSetting, Locale deviceLocale)',
            'public static String t(String persistedSetting, Locale deviceLocale, String key)',
            'public static String format(String persistedSetting, Locale deviceLocale, String key, Object... args)',
            'String.format(localeFor(active),',
        ):
            self.assertIn(signature, text)
        # Missing active-locale key falls back to EN; missing in EN returns the key itself.
        self.assertIn('if (value == null) value = EN.get(key);', text)
        self.assertIn('return value == null ? key : value;', text)
        # Every locale in the selector is supported.
        for tag in ('pt-BR', 'ru', 'zh'):
            self.assertIn(f'"{tag}"', text)

    def test_ui_language_settings_and_backup_default(self):
        sources = java_sources()
        rules = sources['SettingsBackupRules.java']
        control = sources['Control.java']
        backup = sources['SettingsBackup.java']
        self.assertIn('ui_language', re.search(r'SETTINGS=\((.*?)\);', rules, re.S).group(1))
        self.assertIn('Arrays.asList("auto","en","pt-BR","ru","zh").contains(value)', rules)
        # Backup snapshot/restore keeps ui_language (not excluded as a sensitive/session blob).
        self.assertIn('for(String key:SettingsBackupRules.SETTINGS)if(p.containsKey(key))settings.put(key,p.getProperty(key));', backup)
        self.assertIn('for(String key:SettingsBackupRules.SETTINGS)if(settings.has(key))props.setProperty(key,settings.getString(key));', backup)
        self.assertNotIn('ui_language', backup)
        # Control default, load, snapshot and import fallback.
        self.assertIn('private static volatile String uiLanguage=I18n.AUTO;', control)
        self.assertIn('uiLanguage=I18n.AUTO;', control)
        self.assertIn('uiLanguage=I18n.normalizeTag(p.getProperty(I18n.SETTING_KEY,I18n.AUTO));', control)
        self.assertIn('p.setProperty(I18n.SETTING_KEY,I18n.normalizeTag(uiLanguage));', control)
        self.assertIn('if(!incoming.containsKey(I18n.SETTING_KEY))merged.setProperty(I18n.SETTING_KEY,I18n.AUTO);', control)
        # Validation accepts a backup with no ui_language key: keys are validated one by one.
        self.assertIn('for(String key:keys(settings))setting(key,settings.get(key));', rules)
        # Language selector and live refresh are wired in SettingsPanel.
        panel = (ROOT / 'src/dev/pgrazor/SettingsPanel.java').read_text(encoding='utf-8')
        for token in ('I18n.AUTO,"en","pt-BR","ru","zh"', 'Control.setUiLanguage(tag)', 'rebuildForLanguage()', 'buildLanguagePage()'):
            self.assertIn(token, panel)
        # ui_language lives in the profile-scoped Control settings file, so account restarts keep it:
        # neither AccountRestartActivity nor the identity-mismatch switch path reloads or resets it.
        restart = (ROOT / 'src/dev/pgrazor/AccountRestartActivity.java').read_text(encoding='utf-8')
        self.assertNotIn('uiLanguage', restart)
        self.assertNotIn('ui_language', restart)
        self.assertNotIn('setUiLanguage', restart)
        # Localized UI text may use I18n.t, but restart must never change the saved language.
        self.assertNotIn('I18n.SETTING_KEY', restart)
        self.assertNotIn('I18n.normalizeTag', restart)
        profiles = (ROOT / 'src/dev/pgrazor/AccountProfiles.java').read_text(encoding='utf-8')
        self.assertIn('SETTINGS_FILE="pgrazor-settings-v1.properties"', profiles)
        self.assertIn('store.settingsOwner(startupId)', profiles)
        self.assertIn('Control.flushAccountWrites();', profiles)
        # Pad overlays refresh from I18n each tick.
        pad = (ROOT / 'src/dev/pgrazor/Pad.java').read_text(encoding='utf-8')
        self.assertIn('I18n.format("autopilot_banner"', pad)
        # Russian labels and captions wrap instead of clipping: switch rows grow, action rows wrap up to
        # four lines and ellipsize, and captions/checkboxes are unrestricted.
        self.assertIn('TextView t=text(label,(int)Theme.TYPE_BODY,ink());t.setLineSpacing(0,1.2f);t.setPadding(0,0,dp(8),0);r.addView(t',
                      panel)
        ui = (ROOT / 'src/dev/pgrazor/SettingsUi.java').read_text(encoding='utf-8')
        self.assertIn('setMaxLines(4);\n            setEllipsize(TextUtils.TruncateAt.END);', ui)
        # Search keeps English fallback synonyms even in other locales.
        search = (ROOT / 'src/dev/pgrazor/SettingsSearch.java').read_text(encoding='utf-8')
        self.assertIn('I18n.englishEquivalent(name)', search)
        self.assertIn('normalize(synonyms(english))', search)

    def test_normalize_and_resolve_on_jvm(self):
        home = Path(os.environ.get('JAVA_HOME', '')) / 'bin'
        suffix = '.exe' if os.name == 'nt' else ''
        javac = str(home / ('javac' + suffix)) if (home / ('javac' + suffix)).is_file() else shutil.which('javac')
        java = str(home / ('java' + suffix)) if (home / ('java' + suffix)).is_file() else shutil.which('java')
        if not javac or not java:
            self.skipTest('JDK required for locale resolution JVM checks')
        test_source = r'''package dev.pgrazor;
import java.util.Locale;
public final class I18nTest {
    private static void eq(String actual, String expected, String label) {
        if (!expected.equals(actual)) throw new AssertionError(label + ": " + actual + " != " + expected);
    }
    public static void main(String[] args) {
        eq(I18n.normalizeTag(null), "auto", "null");
        eq(I18n.normalizeTag("  "), "auto", "blank");
        eq(I18n.normalizeTag("auto"), "auto", "auto");
        eq(I18n.normalizeTag("pt"), "pt-BR", "pt");
        eq(I18n.normalizeTag("pt-BR"), "pt-BR", "pt-BR");
        eq(I18n.normalizeTag("pt-PT"), "pt-BR", "pt-PT");
        eq(I18n.normalizeTag("pt_BR"), "pt-BR", "pt_BR");
        eq(I18n.normalizeTag("ru"), "ru", "ru");
        eq(I18n.normalizeTag("ru-RU"), "ru", "ru-RU");
        eq(I18n.normalizeTag("zh"), "zh", "zh");
        eq(I18n.normalizeTag("zh-CN"), "zh", "zh-CN");
        eq(I18n.normalizeTag("zh-TW"), "zh", "zh-TW");
        eq(I18n.normalizeTag("zh-Hans"), "zh", "zh-Hans");
        eq(I18n.normalizeTag("fr-FR"), "en", "fr-FR normalize");
        eq(I18n.detectInitialLocale(null), "en", "null locale");
        eq(I18n.detectInitialLocale(new Locale("pt", "BR")), "pt-BR", "detect pt");
        eq(I18n.detectInitialLocale(new Locale("ru", "RU")), "ru", "detect ru");
        eq(I18n.detectInitialLocale(Locale.SIMPLIFIED_CHINESE), "zh", "detect zh");
        eq(I18n.detectInitialLocale(Locale.FRANCE), "en", "detect fr");
        eq(I18n.resolveActiveLocale("auto", new Locale("pt", "BR")), "pt-BR", "auto pt");
        eq(I18n.resolveActiveLocale("auto", new Locale("ru", "RU")), "ru", "auto ru");
        eq(I18n.resolveActiveLocale("auto", Locale.CHINA), "zh", "auto zh");
        eq(I18n.resolveActiveLocale("auto", Locale.FRANCE), "en", "auto fr");
        eq(I18n.resolveActiveLocale("auto", null), "en", "auto null");
        eq(I18n.resolveActiveLocale(null, new Locale("pt", "BR")), "pt-BR", "null pt");
        eq(I18n.resolveActiveLocale("", Locale.JAPAN), "en", "blank jp");
        eq(I18n.resolveActiveLocale("pt-PT", Locale.FRANCE), "pt-BR", "pt-PT");
        eq(I18n.resolveActiveLocale("zh-TW", Locale.US), "zh", "zh-TW");
        eq(I18n.resolveActiveLocale("fr-FR", new Locale("pt", "BR")), "en", "fr-FR active");
        eq(I18n.t("ru", Locale.US, "no.such.key"), "no.such.key", "missing key");
        eq(I18n.t("en", Locale.US, "cancel"), "Cancel", "en key");
        eq(I18n.t("pt-BR", Locale.US, "cancel"), "Cancelar", "pt key");
        eq(I18n.t("zh", Locale.US, "cancel"), "取消", "zh key");
        eq(I18n.t("zz", Locale.US, "cancel"), "Cancel", "unknown falls back to en");
        if (!I18n.format("pt-BR", Locale.US, "worldmap_selected_coords", 1.5, 2.5).equals("Selecionado: 1,500000, 2,500000"))
            throw new AssertionError("pt-BR number formatting: " + I18n.format("pt-BR", Locale.US, "worldmap_selected_coords", 1.5, 2.5));
        System.out.println("PASS i18n catalog");
    }
}
'''
        with tempfile.TemporaryDirectory(prefix='pgrazor-i18n-') as work:
            source = Path(work) / 'I18nTest.java'
            source.write_text(test_source, encoding='utf-8')
            result = subprocess.run([javac, '-encoding', 'UTF-8', '-d', work, str(I18N), str(source)],
                                    capture_output=True, text=True, timeout=45)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([java, '-cp', work, 'dev.pgrazor.I18nTest'],
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS i18n catalog', result.stdout)
            result = subprocess.run([javac, '-encoding', 'UTF-8', '-d', work, str(I18N),
                                     str(ROOT / 'src/dev/pgrazor/UiViewportPolicy.java'),
                                     str(ROOT / 'test/I18nLayoutTest.java')],
                                    capture_output=True, text=True, timeout=45)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([java, '-cp', work, 'dev.pgrazor.I18nLayoutTest'],
                                    capture_output=True, text=True, timeout=20)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS i18n layout', result.stdout)


if __name__ == '__main__':
    unittest.main()
