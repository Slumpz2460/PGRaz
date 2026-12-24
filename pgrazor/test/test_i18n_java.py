"""Device-free checks for the PGRazor i18n catalog, locale resolution and ui_language settings."""
from pathlib import Path
import os
import re
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / 'src/dev/pgrazor'
I18N = SRC / 'I18n.java'
SETTINGS = SRC / 'SettingsBackupRules.java'
CONTROL = SRC / 'Control.java'
BACKUP = SRC / 'SettingsBackup.java'

SUPPORTED = (
    'en', 'es', 'fr', 'ar', 'pt-BR', 'ru', 'zh', 'ja', 'de', 'ko', 'it', 'tr',
    'id', 'nl', 'sv', 'nb', 'da', 'el', 'th', 'vi', 'fa', 'pl', 'uk', 'he', 'ms',
)
RTL = ('ar', 'fa', 'he')
NATIVE_NAMES = {
    'en': 'English', 'es': 'Español', 'fr': 'Français', 'ar': 'العربية',
    'pt-BR': 'Português (Brasil)', 'ru': 'Русский', 'zh': '中文', 'ja': '日本語',
    'de': 'Deutsch', 'ko': '한국어', 'it': 'Italiano', 'tr': 'Türkçe',
    'id': 'Bahasa Indonesia', 'nl': 'Nederlands', 'sv': 'Svenska', 'nb': 'Norsk',
    'da': 'Dansk', 'el': 'Ελληνικά', 'th': 'ไทย', 'vi': 'Tiếng Việt',
    'fa': 'فارسی', 'pl': 'Polski', 'uk': 'Українська', 'he': 'עברית',
    'ms': 'Bahasa Melayu',
}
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
LANGUAGE_KEYS = {
    'en': 'language_en', 'es': 'language_es', 'fr': 'language_fr', 'ar': 'language_ar',
    'pt-BR': 'language_pt', 'ru': 'language_ru', 'zh': 'language_zh', 'ja': 'language_ja',
    'de': 'language_de', 'ko': 'language_ko', 'it': 'language_it', 'tr': 'language_tr',
    'id': 'language_id', 'nl': 'language_nl', 'sv': 'language_sv', 'nb': 'language_nb',
    'da': 'language_da', 'el': 'language_el', 'th': 'language_th', 'vi': 'language_vi',
    'fa': 'language_fa', 'pl': 'language_pl', 'uk': 'language_uk', 'he': 'language_he',
    'ms': 'language_ms',
}

FORMAT = re.compile(r'%(?:(\d+)\$)?([-#+ 0,(<]*)(\d*)(?:\.(\d+))?([a-zA-Z%])')
ENTRY = re.compile(r'^\s*"([^"]+)"\s*,\s*"((?:[^"\\]|\\.)*)"\s*,?\s*$', re.M)
CHUNK = re.compile(r'private static String\[\] \w+\(\) \{ return new String\[\]\{(.*?)\n    \}; \}', re.S)
JAVA_ESCAPE = re.compile(r'\\(u[0-9a-fA-F]{4}|["\\/bfnrt])')


def java_unescape(value):
    def repl(match):
        escape = match.group(1)
        if escape[0] == 'u':
            return chr(int(escape[1:], 16))
        return {'"': '"', '\\': '\\', '/': '/', 'b': '\b', 'f': '\f', 'n': '\n', 'r': '\r', 't': '\t'}[escape]
    text = JAVA_ESCAPE.sub(repl, value)
    return text.encode('utf-16', 'surrogatepass').decode('utf-16')


def java_sources():
    return {
        'Control.java': CONTROL.read_text(encoding='utf-8'),
        'SettingsBackupRules.java': SETTINGS.read_text(encoding='utf-8'),
        'SettingsBackup.java': BACKUP.read_text(encoding='utf-8'),
    }


def tables():
    """All 25 locale tables parsed from their per-locale I18nData*.java chunk methods."""
    found = {}
    for tag in SUPPORTED:
        path = SRC / DATA_CLASSES[tag]
        if not path.is_file():
            raise AssertionError(f'missing locale data class: {path.name}')
        text = path.read_text(encoding='utf-8')
        methods = CHUNK.findall(text)
        if not methods:
            raise AssertionError(f'{path.name} has no chunk methods')
        table = {}
        for body in methods:
            for key, value in ENTRY.findall(body):
                if key in table:
                    raise AssertionError(f'{path.name} duplicates key {key}')
                table[key] = java_unescape(value)
        found[tag] = table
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
        self.assertEqual(set(catalog), set(SUPPORTED))
        self.assertGreater(len(catalog['en']), 50)
        for tag in SUPPORTED:
            self.assertIn(LANGUAGE_KEYS[tag], catalog['en'])
            self.assertEqual(catalog[tag][LANGUAGE_KEYS[tag]], NATIVE_NAMES[tag])
            missing = sorted(set(catalog['en']) - set(catalog[tag]))
            self.assertEqual(missing, [], f'{tag} is missing keys')
            extra = sorted(set(catalog[tag]) - set(catalog['en']))
            self.assertEqual(extra, [], f'{tag} has keys not in EN')
        for tag, table in catalog.items():
            for key, value in table.items():
                self.assertTrue(value.strip(), f'{tag}.{key} is empty')

    def test_format_placeholders_match_english(self):
        catalog = tables()
        for tag in SUPPORTED:
            if tag == 'en':
                continue
            for key, english in catalog['en'].items():
                translated = catalog[tag][key]
                self.assertEqual(
                    format_kinds(translated), format_kinds(english),
                    f'{tag}.{key} placeholders differ: {translated!r} vs {english!r}')

    def test_required_api_and_fallback_contract(self):
        text = I18N.read_text(encoding='utf-8')
        for signature in (
            'public static String normalizeTag(String raw)',
            'public static String detectInitialLocale(Locale deviceLocale)',
            'public static String resolveActiveLocale(String persistedSetting, Locale deviceLocale)',
            'public static Locale localeFor(String activeTag)',
            'public static boolean isRtl(String tag)',
            'public static String t(String persistedSetting, Locale deviceLocale, String key)',
            'public static String format(String persistedSetting, Locale deviceLocale, String key, Object... args)',
            'public static String activeTag()',
            'public static String t(String key)',
            'public static String format(String key, Object... args)',
            'String.format(localeFor(active),',
        ):
            self.assertIn(signature, text)
        # Missing active-locale key falls back to EN; missing in EN returns the key itself.
        self.assertIn('if (value == null) value = EN.get(key);', text)
        self.assertIn('return value == null ? key : value;', text)
        # Every locale in the selector is supported.
        for tag in SUPPORTED:
            self.assertIn(f'"{tag}"', text)
        # Legacy Android codes normalize to the modern tags.
        for alias in ('"in"', '"iw"', '"no"', '"nn"'):
            self.assertIn(alias, text)

    def test_ui_language_settings_and_backup_default(self):
        sources = java_sources()
        rules = sources['SettingsBackupRules.java']
        control = sources['Control.java']
        backup = sources['SettingsBackup.java']
        self.assertIn('ui_language', re.search(r'SETTINGS=\((.*?)\);', rules, re.S).group(1))
        self.assertIn('Arrays.asList(I18n.UI_LANGUAGE_VALUES).contains(value)', rules)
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
        panel = (SRC / 'SettingsPanel.java').read_text(encoding='utf-8')
        for token in (
            'I18n.AUTO,"en","es","fr","ar","pt-BR","ru","zh","ja","de","ko","it","tr","id","nl","sv","nb","da","el","th","vi","fa","pl","uk","he","ms"',
            '"language_auto","language_en","language_es","language_fr","language_ar","language_pt","language_ru","language_zh","language_ja","language_de","language_ko","language_it","language_tr","language_id","language_nl","language_sv","language_nb","language_da","language_el","language_th","language_vi","language_fa","language_pl","language_uk","language_he","language_ms"',
            'Control.setUiLanguage(tag)', 'rebuildForLanguage()', 'buildLanguagePage()',
            'private void applyLayoutDirection()', 'I18n.isRtl(I18n.activeTag())',
            'View.LAYOUT_DIRECTION_RTL', 'View.TEXT_DIRECTION_RTL',
        ):
            self.assertIn(token, panel)
        # The floating R quick menu also flips direction when the language changes.
        quick = (SRC / 'QuickMenu.java').read_text(encoding='utf-8')
        for token in (
            'private void applyLayoutDirection()', 'I18n.isRtl(I18n.activeTag())',
            'root.setLayoutDirection(dir)', 'root.setTextDirection(textDir)',
            'card.setLayoutDirection(dir)', 'card.setTextDirection(textDir)',
            'View.LAYOUT_DIRECTION_RTL', 'View.TEXT_DIRECTION_RTL',
        ):
            self.assertIn(token, quick)
        # ui_language lives in the profile-scoped Control settings file, so account restarts keep it:
        # neither AccountRestartActivity nor the identity-mismatch switch path reloads or resets it.
        restart = (SRC / 'AccountRestartActivity.java').read_text(encoding='utf-8')
        self.assertNotIn('uiLanguage', restart)
        self.assertNotIn('ui_language', restart)
        self.assertNotIn('setUiLanguage', restart)
        # Localized UI text may use I18n.t, but restart must never change the saved language.
        self.assertNotIn('I18n.SETTING_KEY', restart)
        self.assertNotIn('I18n.normalizeTag', restart)
        profiles = (SRC / 'AccountProfiles.java').read_text(encoding='utf-8')
        self.assertIn('SETTINGS_FILE="pgrazor-settings-v1.properties"', profiles)
        self.assertIn('store.settingsOwner(startupId)', profiles)
        self.assertIn('Control.flushAccountWrites();', profiles)
        # Pad overlays refresh from I18n each tick.
        pad = (SRC / 'Pad.java').read_text(encoding='utf-8')
        self.assertIn('I18n.format("autopilot_banner"', pad)
        # Russian labels and captions wrap instead of clipping: switch rows grow, action rows wrap up to
        # four lines and ellipsize, and captions/checkboxes are unrestricted.
        self.assertIn('TextView t=text(label,(int)Theme.TYPE_BODY,ink());t.setLineSpacing(0,1.2f);t.setPadding(0,0,dp(8),0);r.addView(t',
                      panel)
        ui = (SRC / 'SettingsUi.java').read_text(encoding='utf-8')
        self.assertIn('setMaxLines(4);\n            setEllipsize(TextUtils.TruncateAt.END);', ui)
        # Search keeps English fallback synonyms even in other locales.
        search = (SRC / 'SettingsSearch.java').read_text(encoding='utf-8')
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
        eq(I18n.normalizeTag("fr"), "fr", "fr");
        eq(I18n.normalizeTag("fr-FR"), "fr", "fr-FR normalize");
        eq(I18n.normalizeTag("ES-mx"), "es", "ES-mx");
        eq(I18n.normalizeTag("ar-EG"), "ar", "ar-EG");
        eq(I18n.normalizeTag("ja-JP"), "ja", "ja-JP");
        eq(I18n.normalizeTag("de-AT"), "de", "de-AT");
        eq(I18n.normalizeTag("ko-KR"), "ko", "ko-KR");
        eq(I18n.normalizeTag("it-IT"), "it", "it-IT");
        eq(I18n.normalizeTag("tr-TR"), "tr", "tr-TR");
        eq(I18n.normalizeTag("id"), "id", "id");
        eq(I18n.normalizeTag("in"), "id", "in");
        eq(I18n.normalizeTag("in-ID"), "id", "in-ID");
        eq(I18n.normalizeTag("nl-NL"), "nl", "nl-NL");
        eq(I18n.normalizeTag("sv-SE"), "sv", "sv-SE");
        eq(I18n.normalizeTag("nb"), "nb", "nb");
        eq(I18n.normalizeTag("no"), "nb", "no");
        eq(I18n.normalizeTag("nn"), "nb", "nn");
        eq(I18n.normalizeTag("no-NO"), "nb", "no-NO");
        eq(I18n.normalizeTag("nn-NO"), "nb", "nn-NO");
        eq(I18n.normalizeTag("da-DK"), "da", "da-DK");
        eq(I18n.normalizeTag("el-GR"), "el", "el-GR");
        eq(I18n.normalizeTag("th-TH"), "th", "th-TH");
        eq(I18n.normalizeTag("vi-VN"), "vi", "vi-VN");
        eq(I18n.normalizeTag("fa-IR"), "fa", "fa-IR");
        eq(I18n.normalizeTag("pl-PL"), "pl", "pl-PL");
        eq(I18n.normalizeTag("uk-UA"), "uk", "uk-UA");
        eq(I18n.normalizeTag("he"), "he", "he");
        eq(I18n.normalizeTag("iw"), "he", "iw");
        eq(I18n.normalizeTag("iw-IL"), "he", "iw-IL");
        eq(I18n.normalizeTag("he-IL"), "he", "he-IL");
        eq(I18n.normalizeTag("ms-MY"), "ms", "ms-MY");
        eq(I18n.normalizeTag("xx-YY"), "en", "unknown normalize");
        eq(I18n.normalizeTag("zz"), "en", "unknown normalize 2");
        for (String tag : I18n.SUPPORTED) eq(I18n.normalizeTag(tag), tag, "supported " + tag);
        eq(I18n.detectInitialLocale(null), "en", "null locale");
        eq(I18n.detectInitialLocale(new Locale("pt", "BR")), "pt-BR", "detect pt");
        eq(I18n.detectInitialLocale(new Locale("ru", "RU")), "ru", "detect ru");
        eq(I18n.detectInitialLocale(Locale.SIMPLIFIED_CHINESE), "zh", "detect zh");
        eq(I18n.detectInitialLocale(Locale.FRANCE), "fr", "detect fr");
        eq(I18n.detectInitialLocale(Locale.JAPAN), "ja", "detect ja");
        eq(I18n.detectInitialLocale(Locale.GERMANY), "de", "detect de");
        eq(I18n.detectInitialLocale(new Locale("es", "MX")), "es", "detect es");
        eq(I18n.detectInitialLocale(new Locale("id", "ID")), "id", "detect id");
        eq(I18n.detectInitialLocale(new Locale("he", "IL")), "he", "detect he");
        eq(I18n.detectInitialLocale(new Locale("no", "NO")), "nb", "detect no");
        eq(I18n.detectInitialLocale(new Locale("nn", "NO")), "nb", "detect nn");
        eq(I18n.detectInitialLocale(new Locale("xx", "YY")), "en", "detect unknown");
        eq(I18n.resolveActiveLocale("auto", new Locale("pt", "BR")), "pt-BR", "auto pt");
        eq(I18n.resolveActiveLocale("auto", new Locale("ru", "RU")), "ru", "auto ru");
        eq(I18n.resolveActiveLocale("auto", Locale.CHINA), "zh", "auto zh");
        eq(I18n.resolveActiveLocale("auto", Locale.FRANCE), "fr", "auto fr");
        eq(I18n.resolveActiveLocale("auto", Locale.JAPAN), "ja", "auto ja");
        eq(I18n.resolveActiveLocale("auto", new Locale("xx", "YY")), "en", "auto unknown");
        eq(I18n.resolveActiveLocale("auto", null), "en", "auto null");
        eq(I18n.resolveActiveLocale(null, new Locale("pt", "BR")), "pt-BR", "null pt");
        eq(I18n.resolveActiveLocale("", Locale.JAPAN), "ja", "blank jp");
        eq(I18n.resolveActiveLocale("pt-PT", Locale.FRANCE), "pt-BR", "pt-PT");
        eq(I18n.resolveActiveLocale("zh-TW", Locale.US), "zh", "zh-TW");
        eq(I18n.resolveActiveLocale("fr-FR", new Locale("pt", "BR")), "fr", "fr-FR active");
        eq(I18n.resolveActiveLocale("iw-IL", Locale.US), "he", "iw-IL active");
        eq(I18n.resolveActiveLocale("zz-YY", Locale.FRANCE), "en", "unknown setting falls back to en");
        for (String tag : I18n.SUPPORTED) {
            boolean expected = tag.equals("ar") || tag.equals("fa") || tag.equals("he");
            if (I18n.isRtl(tag) != expected) throw new AssertionError("isRtl " + tag);
            if (I18n.isRtl(I18n.normalizeTag(tag)) != expected) throw new AssertionError("isRtl normalized " + tag);
        }
        if (!I18n.isRtl("iw")) throw new AssertionError("isRtl iw");
        if (!I18n.isRtl("he-IL")) throw new AssertionError("isRtl he-IL");
        if (!I18n.isRtl("ar-EG")) throw new AssertionError("isRtl ar-EG");
        if (!I18n.isRtl("fa-IR")) throw new AssertionError("isRtl fa-IR");
        if (I18n.isRtl("en")) throw new AssertionError("isRtl en");
        if (I18n.isRtl("auto")) throw new AssertionError("isRtl auto");
        if (I18n.isRtl("xx")) throw new AssertionError("isRtl unknown");
        eq(I18n.t("ru", Locale.US, "no.such.key"), "no.such.key", "missing key");
        eq(I18n.t("en", Locale.US, "cancel"), "Cancel", "en key");
        eq(I18n.t("pt-BR", Locale.US, "cancel"), "Cancelar", "pt key");
        eq(I18n.t("zh", Locale.US, "cancel"), "取消", "zh key");
        eq(I18n.t("es", Locale.US, "cancel"), "Cancelar", "es key");
        eq(I18n.t("fr", Locale.US, "cancel"), "Annuler", "fr key");
        eq(I18n.t("ar", Locale.US, "cancel"), "إلغاء", "ar key");
        eq(I18n.t("ja", Locale.US, "cancel"), "キャンセル", "ja key");
        eq(I18n.t("de", Locale.US, "cancel"), "Abbrechen", "de key");
        eq(I18n.t("he", Locale.US, "cancel"), "ביטול", "he key");
        eq(I18n.t("zz", Locale.US, "cancel"), "Cancel", "unknown falls back to en");
        for (String tag : I18n.SUPPORTED) {
            if (I18n.t(tag, Locale.US, "cancel").equals("cancel")) throw new AssertionError("missing cancel " + tag);
        }
        if (!I18n.format("pt-BR", Locale.US, "worldmap_selected_coords", 1.5, 2.5).equals("Selecionado: 1,500000, 2,500000"))
            throw new AssertionError("pt-BR number formatting: " + I18n.format("pt-BR", Locale.US, "worldmap_selected_coords", 1.5, 2.5));
        if (!I18n.format("de", Locale.US, "worldmap_selected_coords", 1.5, 2.5).contains("1,500000"))
            throw new AssertionError("de number formatting: " + I18n.format("de", Locale.US, "worldmap_selected_coords", 1.5, 2.5));
        System.out.println("PASS i18n catalog");
    }
}
'''
        data_sources = [str(p) for p in sorted(SRC.glob('I18nData*.java'))]
        with tempfile.TemporaryDirectory(prefix='pgrazor-i18n-') as work:
            source = Path(work) / 'I18nTest.java'
            source.write_text(test_source, encoding='utf-8')
            result = subprocess.run([javac, '-encoding', 'UTF-8', '-d', work, str(I18N), *data_sources, str(source)],
                                    capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([java, '-cp', work, 'dev.pgrazor.I18nTest'],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS i18n catalog', result.stdout)
            result = subprocess.run([javac, '-encoding', 'UTF-8', '-d', work, str(I18N), *data_sources,
                                     str(SRC / 'UiViewportPolicy.java'),
                                     str(ROOT / 'test/I18nLayoutTest.java')],
                                    capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            result = subprocess.run([java, '-cp', work, 'dev.pgrazor.I18nLayoutTest'],
                                    capture_output=True, text=True, timeout=30)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn('PASS i18n layout', result.stdout)


if __name__ == '__main__':
    unittest.main()
