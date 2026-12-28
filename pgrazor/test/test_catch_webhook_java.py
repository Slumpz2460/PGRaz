"""Host-JVM checks for catch webhook normalization, sprite/background packs and source guards."""
from pathlib import Path
import os
import re
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_control_java import android_sdk_path, java_tools

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "src/dev/pgrazor"
PURE = ("PackCache.java", "BackgroundCatalog.java", "CatchEventNormalizer.java",
        "CatchSpriteResolver.java", "CatchBackgroundResolver.java", "DiscordWebhookPayload.java")


def json_sources(work):
    sdk = android_sdk_path()
    found = sorted((sdk / "sources").glob("android-*/org/json"), reverse=True)
    if not found:
        return None
    sources = []
    for original in found[0].glob("*.java"):
        text = original.read_text(encoding="utf-8")
        text = re.sub(r"^import (?:static )?(?:android\.|libcore\.).*;\s*$", "", text, flags=re.M)
        text = re.sub(r"@(?:UnsupportedAppUsage|SystemApi|NonNull|Nullable)(?:\([^)]*\))?\s*", "", text)
        target = work / original.name
        target.write_text(text, encoding="utf-8")
        sources.append(target)
    return sources


class CatchWebhookJvmTests(unittest.TestCase):
    def test_normalizer_packs_and_payloads_on_jvm(self):
        compiler, runtime = java_tools()
        with tempfile.TemporaryDirectory(prefix="pgrazor-webhook-") as directory:
            work = Path(directory)
            sources = [SRC / name for name in PURE] + [ROOT / "test/CatchWebhookTest.java"]
            bundled = json_sources(work)
            classpath = []
            if bundled:
                sources.extend(bundled)
            else:
                jar = os.environ.get("PGRAZOR_JSON_JAR")
                if not jar or not Path(jar).is_file():
                    self.skipTest("Android SDK org.json sources or PGRAZOR_JSON_JAR are required")
                classpath.append(jar)
            classes = work / "classes"
            classes.mkdir()
            args = [str(compiler), "-encoding", "UTF-8"]
            if classpath:
                args += ["-cp", os.pathsep.join(classpath)]
            args += ["-d", str(classes), *map(str, sources)]
            compiled = subprocess.run(args, capture_output=True, text=True, timeout=120)
            self.assertEqual(compiled.returncode, 0, compiled.stdout + compiled.stderr)
            args = [str(runtime), "-cp", str(classes) + (os.pathsep + os.pathsep.join(classpath) if classpath else ""),
                    "dev.pgrazor.CatchWebhookTest"]
            result = subprocess.run(args, capture_output=True, text=True, timeout=120)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn("PASS catch webhook normalizer, sprite/background packs and payloads", result.stdout)


class CatchWebhookSourceTests(unittest.TestCase):
    def source(self, name):
        return (SRC / name).read_text(encoding="utf-8")

    def test_renderer_layers_background_sprite_badges_with_theme_gradient_fallback(self):
        renderer = self.source("CatchWebhookCardRenderer.java")
        self.assertIn("LinearGradient", renderer)
        self.assertIn("opaque(Theme.bg())", renderer)
        self.assertIn("opaque(Theme.surface())", renderer)
        self.assertIn("opaque(Theme.accent())", renderer)
        self.assertIn("background != null", renderer)
        self.assertIn("sprite != null", renderer)
        self.assertIn("CatchEventNormalizer.badgeList(safe)", renderer)
        self.assertLess(renderer.index("// Layer 1: background"), renderer.index("// Layer 2: sprite"))
        self.assertLess(renderer.index("// Layer 2: sprite"), renderer.index("// Layer 3: badges"))
        self.assertIn("catch.png", self.source("DiscordWebhook.java"))

    def test_sprite_defaults_match_release_asset(self):
        resolver = self.source("CatchSpriteResolver.java")
        self.assertIn("https://github.com/Slumpz2460/PGRaz/releases/download/v0.3.31/pgraz_sprites_pack.zip", resolver)
        self.assertIn("9cbb5ce1c922d570682244fab49060171b8f67aea706b6ea0b7399dd8eecba35", resolver)
        self.assertIn('"pgraz_sprites_pack/"', resolver)
        self.assertIn("pgraz_sprites_pack/sprite_index.json", resolver)
        self.assertIn("pgraz_sprites_pack/manifest.json", resolver)
        self.assertIn("/sdcard/Download/", resolver)

    def test_settings_panel_webhooks_page_and_controls(self):
        panel = self.source("SettingsPanel.java")
        self.assertIn('page(MenuIcon.SETTINGS, "Discord Webhooks")', panel)
        self.assertIn("buildWebhooksPage()", panel)
        self.assertIn("qm_return_to_tabs", panel)
        for marker in ("DiscordWebhook.enabled()", "TYPE_TEXT_VARIATION_PASSWORD", "Send Test Webhook",
                       "Download/Sync sprites", "Clear sprite cache", "Sync backgrounds", "Clear background cache",
                       "CatchEventNormalizer.BADGE_SHUNDO", "CatchEventNormalizer.BADGE_HUNDO",
                       "CatchEventNormalizer.BADGE_SHINY", "CatchEventNormalizer.BADGE_COSTUME",
                       "CatchEventNormalizer.BADGE_BG", "CatchEventNormalizer.FILTER_ALL",
                       "CatchEventNormalizer.FILTER_CARD_PNG", "Status: "):
            self.assertIn(marker, panel, "webhook page missing " + marker)
        # The webhook page uses Theme helpers only, never opaque white fills.
        page = panel[panel.index("private void buildWebhooksPage()"):panel.index("private void buildAccountsPage()")]
        self.assertNotIn("0xffffffff", page)
        self.assertNotIn("Color.WHITE", page)
        field = panel[panel.index("private EditText webhookField("):panel.index("private void buildWebhooksPage()")]
        self.assertIn("SettingsUi.fieldBackground(activity)", field)
        self.assertIn("SettingsUi.TAG_PLAIN_FIELD", field)

    def test_send_test_webhook_keeps_cache_and_requeries_status(self):
        panel = self.source("SettingsPanel.java")
        start = panel.index('webhookTestButton = button("Send Test Webhook")')
        end = panel.index('LinearLayout filters = group(page, "Event filters")')
        block = panel[start:end]
        for forbidden in ("clearSpriteCache", "clearBackgroundCache", "clearCache", ".delete(",
                          "setSpritePackUrl", "setSpritePackSha256", "setBackgroundPackUrl", "setBackgroundPackSha256",
                          "setEnabled(false)"):
            self.assertNotIn(forbidden, block, "Send Test Webhook must not touch caches or pack prefs: " + forbidden)
        self.assertIn("refreshWebhooks()", block, "Send Test Webhook callback must re-query pack status")
        refresh = panel[panel.index("private void refreshWebhooks()"):panel.index("private void buildAccountsPage()")]
        # refreshWebhooks force-reverifies so a new/cached/override pack recovers from Missing.
        self.assertIn("DiscordWebhook.spriteStatus(true)", refresh)
        self.assertIn("DiscordWebhook.backgroundStatus(true)", refresh)

    def test_send_test_webhook_uses_multipart_test_card(self):
        webhook = self.source("DiscordWebhook.java")
        start = webhook.index("static void sendTest(")
        end = webhook.index("static void onCatchRecord(")
        block = webhook[start:end]
        self.assertIn("postMultipart(", block)
        self.assertIn("CatchWebhookCardRenderer.renderTestCard()", block)
        self.assertIn("testCardFallbackPng()", block)
        self.assertIn("TEST_CARD_FILENAME", block)
        self.assertNotIn("postJson(url, DiscordWebhookPayload.testPayloadJson())", block)
        payload = self.source("DiscordWebhookPayload.java")
        self.assertIn("attachment://test_card.png", payload)
        self.assertIn("test_card.png", payload)
        self.assertIn("testCardFallbackPng()", payload)
        renderer = self.source("CatchWebhookCardRenderer.java")
        self.assertIn("renderTestCard()", renderer)

    def test_pack_cache_clear_evicts_both_sha_entries_and_force_reverify(self):
        cache = self.source("PackCache.java")
        clear = cache[cache.index("void clearCache()"):]
        self.assertIn("SHA_CACHE.remove(cached.getAbsolutePath())", clear)
        self.assertIn("SHA_CACHE.remove(override.getAbsolutePath())", clear)
        self.assertIn("forgetVerification()", cache)
        self.assertIn("String status(String expectedSha256, boolean forceReverify)", cache)
        sprite = self.source("CatchSpriteResolver.java")
        self.assertIn("status(boolean forceReverify)", sprite)
        self.assertIn("forgetVerification()", sprite)
        background = self.source("CatchBackgroundResolver.java")
        self.assertIn("status(boolean forceReverify)", background)
        self.assertIn("forgetVerification()", background)

    def test_pack_cache_verifies_sha_and_logs_atomic_replace(self):
        cache = self.source("PackCache.java")
        self.assertIn("boolean valid(File file, String expectedSha256)", cache)
        self.assertIn("sha256Verified", cache)
        self.assertIn("ATOMIC_MOVE", cache)
        self.assertIn("pack-cache", cache)
        self.assertIn("SHA-256 mismatch", cache)
        self.assertIn("using local override", cache)
        self.assertIn("ignoring local override with SHA-256 mismatch", cache)
        self.assertIn("using cached pack", cache)
        resolver = self.source("CatchSpriteResolver.java")
        self.assertIn("pack.status(sha256)", resolver)
        background = self.source("CatchBackgroundResolver.java")
        self.assertIn("pack.status(sha256)", background)
        self.assertIn("pack.valid(pack.overrideFile(), sha256)", background)

    def test_catch_record_hook_and_webhook_guards(self):
        control = self.source("Control.java")
        self.assertIn("DiscordWebhook.onCatchRecord(detail)", control)
        webhook = self.source("DiscordWebhook.java")
        self.assertIn("CatchEventNormalizer.normalize(raw, backgrounds.catalog(), null)", webhook)
        self.assertIn("CatchEventNormalizer.passesFilters(normalized, filters())", webhook)
        self.assertIn("PackCache.HTTP", webhook)
        self.assertIn("postMultipart(url, payload, \"catch.png\", png)", webhook)
        self.assertIn("PREFS = \"pgrazor-webhooks-v1\"", webhook)


if __name__ == "__main__":
    unittest.main()
