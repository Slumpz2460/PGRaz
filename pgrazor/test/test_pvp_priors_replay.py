"""Device-free checks for the PvPoke prior loader and the GBL/rocket replay scorer."""
from pathlib import Path
import json
import shutil
import sqlite3
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
PRIORS = ROOT / "tools/pvp_priors"
sys.path.insert(0, str(PRIORS))

from pvp_prior_loader import (  # noqa: E402
    BayesianMoveScorer, DEFAULT_BUFFS, DEFAULT_DB, DEFAULT_JSON, GENERIC_FALLBACK_KEY,
    PRIOR_FLOOR, PvpPriors, normalize_types,
)
import replay_scorer as replay  # noqa: E402
from replay_scorer import ReplayScorer, extract_events, extract_inner_json  # noqa: E402


class PriorLoaderTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.priors = PvpPriors.load()

    def test_bundle_loads_all_confirmed_rows_and_keys(self):
        self.assertTrue(DEFAULT_JSON.is_file() and DEFAULT_BUFFS.is_file() and DEFAULT_DB.is_file())
        self.assertEqual(len(self.priors.moves_meta), 363)
        self.assertIn("dex:135[13/0]", self.priors.species_priors)
        self.assertIn("dex:302[17/8]", self.priors.species_priors)
        self.assertIn("dex:701[2/3]", self.priors.species_priors)
        self.assertEqual(len(self.priors.buffs), 107)

    def test_typed_then_base_then_generic_fallback(self):
        self.assertEqual(self.priors.resolve_species_key("dex:135[13/0]"), "dex:135[13/0]")
        # Missing typed variant falls back to the base row.
        self.assertIn("dex:302", self.priors.species_priors)
        self.assertEqual(self.priors.resolve_species_key("dex:302[13/0]"), "dex:302")
        # Unknown species falls back to the generic prior.
        self.assertEqual(self.priors.resolve_species_key("dex:99999[1/2]"), GENERIC_FALLBACK_KEY)
        resolved, prior = self.priors.prior_for("dex:99999[1/2]")
        self.assertEqual(resolved, GENERIC_FALLBACK_KEY)
        self.assertGreater(len(prior), 10)
        self.assertAlmostEqual(sum(prior.values()), 1.0, places=5)
        # Alias resolves through to its typed key.
        self.assertEqual(self.priors.resolve_species_key("bulbasaur"), "dex:1[12/4]")

    def test_zero_zero_inherits_session_last_valid_typing(self):
        priors = PvpPriors.load()
        self.assertEqual(priors.resolve_species_key("dex:135[0/0]"), "dex:135")  # no typing yet
        priors.note_typing(0, 13, 0)
        self.assertEqual(priors.resolve_species_key("dex:135[0/0]"), "dex:135[13/0]")
        self.assertEqual(priors.resolve_species_key("dex:135", session_types=(13, "0")), "dex:135[13/0]")
        priors.note_typing(302, "17", "8")
        self.assertEqual(priors.resolve_species_key("dex:302[0/0]"), "dex:302[17/8]")
        # Explicit valid typing wins over the session typing.
        self.assertEqual(priors.resolve_species_key("dex:701[2/3]", session_types=(17, 8)), "dex:701[2/3]")

    def test_bayesian_scorer_floor_keeps_off_meta_moves_positive(self):
        resolved, scorer = self.priors.scorer_for("dex:1[12/4]")
        self.assertEqual(resolved, "dex:1[12/4]")
        posterior = scorer.posterior()
        self.assertGreaterEqual(len(posterior), 3)
        self.assertTrue(all(value >= PRIOR_FLOOR for value in posterior.values()))
        self.assertAlmostEqual(sum(posterior.values()), 1.0, places=6)
        weakest = min(posterior, key=posterior.get)
        for _ in range(6):
            scorer.observe("POWER_WHIP")
        updated = scorer.posterior()
        self.assertGreater(updated["POWER_WHIP"], posterior["POWER_WHIP"])
        self.assertGreaterEqual(updated[weakest], PRIOR_FLOOR - 1e-12)
        self.assertNotEqual(format(updated[weakest], ".4f"), "0.0000")
        self.assertAlmostEqual(sum(updated.values()), 1.0, places=6)
        # An unknown coverage move is added at the floor, never dropped.
        scorer.observe("OFF_META_COVERAGE")
        self.assertGreaterEqual(scorer.probability("OFF_META_COVERAGE"), PRIOR_FLOOR)

    def test_floor_is_applied_to_raw_priors_with_zero_values(self):
        scorer = BayesianMoveScorer({"A": 1.0, "B": 0.0, "C": 0.0})
        self.assertTrue(all(value >= PRIOR_FLOOR for value in scorer.posterior().values()))
        self.assertAlmostEqual(sum(scorer.posterior().values()), 1.0, places=6)

    def test_sqlite_store_loads_same_priors_and_moves(self):
        priors = PvpPriors.load_db()
        self.assertTrue(priors.source.startswith("sqlite:"))
        self.assertGreaterEqual(len(priors.species_priors), 2000)
        self.assertEqual(len(priors.moves_meta), 363)
        self.assertIn("dex:135[13/0]", priors.species_priors)
        self.assertIn("POWER_WHIP", priors.moves_meta)
        resolved, prior = priors.prior_for("dex:135[13/0]")
        self.assertEqual(resolved, "dex:135[13/0]")
        self.assertGreaterEqual(min(prior.values()), PRIOR_FLOOR)
        # Loading the JSON bundle with a db path also accepts the store without breaking.
        combined = PvpPriors.load(db_path=DEFAULT_DB)
        self.assertIn("dex:1[12/4]", combined.species_priors)

    def test_moves_meta_is_separated_for_hud_and_tie_break(self):
        threat = self.priors.hud_threat("VINE_WHIP")
        self.assertGreater(threat["euclid"], 0.0)
        self.assertGreater(threat["ept"], 0.0)
        self.assertEqual(threat["kind"], "fast")
        charged = self.priors.hud_threat("POWER_WHIP")
        self.assertEqual(charged["euclid"], 0.0)
        # Observed slots never get a tie-break bonus.
        self.assertEqual(self.priors.tie_break_bonus("POWER_WHIP", "observed"), 0.0)
        prior_bonus = self.priors.tie_break_bonus("POWER_WHIP", "prior-energy")
        self.assertGreater(prior_bonus, 0.0)
        self.assertLessEqual(abs(prior_bonus), 0.25)
        self.assertLessEqual(abs(self.priors.tie_break_bonus("SLUDGE_BOMB", "prior-energy")), 0.25)

    def test_buff_pills_and_buff_moves_override(self):
        self.assertEqual(self.priors.buff_pills("ACID_SPRAY"), ["DEF-2"])
        self.assertEqual(self.priors.buff_pills("AEROBLAST"), ["ATK+2 12%"])
        self.assertEqual(self.priors.buff_pills("NOT_A_MOVE"), [])
        override = PvpPriors.load(buff_moves={"POWER_WHIP": {"hint": "bait", "expected_atk_delta": 1.0,
                                                             "expected_def_delta": 0.0, "buff_target": "self",
                                                             "buffs": [1, 0], "buff_apply_chance": 0.5}})
        pills = override.buff_pills("POWER_WHIP")
        self.assertIn("ATK+1 50%", pills)
        self.assertIn("BAIT", pills)
        self.assertGreater(override.tie_break_bonus("POWER_WHIP", "prior-energy"),
                           self.priors.tie_break_bonus("POWER_WHIP", "prior-energy"))
        self.assertEqual(override.tie_break_bonus("POWER_WHIP", "observed"), 0.0)

    def test_type_normalization(self):
        self.assertEqual(normalize_types("grass", 4), ("12", "4"))
        self.assertEqual(normalize_types(None, "none"), ("0", "0"))


OBSERVED_BATTLE = json.dumps({
    "combat": True, "phase": "turn", "op": "charged", "species_key": "dex:135[13/0]",
    "move_id": "POWER_WHIP", "move_source": "observed",
})


class ReplayScorerTests(unittest.TestCase):
    def setUp(self):
        self.scorer = ReplayScorer()

    def test_extracts_marked_inner_json_with_combat_or_phase(self):
        line = json.dumps({"ts": 1, "msg": "[smart-battle] turn " + OBSERVED_BATTLE})
        events = extract_events(line)
        self.assertEqual(len(events), 2)
        self.assertEqual(events[1]["move_id"], "POWER_WHIP")
        self.assertIsNone(extract_inner_json('[smart-battle] {"op":"tick","move_id":"X"}'))
        self.assertEqual(extract_inner_json('[auto-rocket] {"combat":"rocket","phase":"grunt","op":"fast"}'),
                         {"combat": "rocket", "phase": "grunt", "op": "fast"})
        plain = extract_events('[auto-rocket] {"combat":"rocket","phase":"grunt","op":"fast","move_id":"MUD_SHOT"}')
        self.assertEqual(plain[0]["phase"], "grunt")
        # Non-combat JSON on a marked line is not extracted.
        self.assertEqual(extract_inner_json('[auto-rocket] {"op":"travel","lat":1}'), None)

    def test_switch_rows_track_foe_but_never_multiply_posteriors(self):
        self.scorer.ingest_line(json.dumps({"op": "switch", "foe_dex": 135, "t1": 13, "t2": 0, "species_key": "dex:135[0/0]"}))
        foe = self.scorer.foes["135"]
        self.assertEqual(foe.key, "dex:135[13/0]")
        self.assertEqual(foe.switches, 1)
        before = foe.scorer.posterior()
        result = self.scorer.ingest({"op": "switch", "foe_dex": 135, "t1": 13, "t2": 0})
        self.assertFalse(result["posterior_mutated"])
        self.assertEqual(foe.scorer.posterior(), before)
        self.assertEqual(foe.scorer.observations, [])
        self.assertEqual(self.scorer.telemetry[-1]["op"], "switch")
        self.assertEqual(foe.switches, 2)
        # A switch that carries new typing updates session typing for later 0/0 foes.
        self.assertEqual(self.scorer.session_types, ("13", "0"))

    def test_shield_ev_gating_skips_spam_and_keeps_real_updates(self):
        base = {"op": "shield", "foe_dex": 1, "t1": 12, "t2": 4, "species_key": "dex:1[12/4]"}
        skip = dict(base, decision="skip", bait_ratio=1.0)
        self.assertFalse(self.scorer.ingest(skip)["accepted"])
        self.assertFalse(self.scorer.ingest(skip)["accepted"])
        foe = self.scorer.foes["1"]
        self.assertEqual(foe.shield_candidates, [])
        # A real ko_prob delta is accepted even on a skip row.
        self.assertTrue(self.scorer.ingest(dict(skip, ko_prob=0.72))["accepted"])
        self.assertFalse(self.scorer.ingest(dict(skip, ko_prob=0.72))["accepted"])  # repeated delta
        self.assertTrue(self.scorer.ingest(dict(skip, ko_prob=0.30))["accepted"])
        # decision=use always updates ShieldEV and records the shield-ev candidate.
        use = dict(base, decision="use", ko_prob=0.30, move_id="POWER_WHIP", shield_ev=0.8, move_source="shield-ev")
        result = self.scorer.ingest(use)
        self.assertTrue(result["accepted"])
        self.assertTrue(result["posterior_mutated"])
        self.assertIn("POWER_WHIP", foe.shield_candidates)
        self.assertEqual(foe.last_ko_prob, 0.30)
        self.assertTrue(self.scorer.ingest(use)["accepted"])

    def test_observed_slot_is_pinned_and_has_no_tie_break(self):
        self.scorer.ingest({"op": "switch", "foe_dex": 1, "t1": 12, "t2": 4})
        # Observe the least likely move so another move keeps the top posterior.
        self.scorer.ingest({"op": "charged", "foe_dex": 1, "t1": 12, "t2": 4,
                            "move_id": "SLUDGE_BOMB", "move_source": "observed"})
        card = self.scorer.match_card()
        observed = [slot for slot in card["slots"] if slot["move_source"] == "observed"]
        self.assertEqual(len(observed), 1)
        self.assertEqual(observed[0]["move_id"], "SLUDGE_BOMB")
        self.assertTrue(observed[0]["pinned"])
        self.assertEqual(observed[0]["confidence"], "observed")
        self.assertEqual(observed[0]["tie_break_bonus"], 0.0)
        self.assertEqual(card["slots"][0], observed[0])  # pinned first
        self.assertIn("observed", card["badges"])
        self.assertLessEqual(len(card["slots"]), 2)
        # Other slots are prior-energy with a bounded tie-break bonus.
        for slot in card["slots"][1:]:
            self.assertEqual(slot["move_source"], "prior-energy")
            self.assertNotEqual(slot["tie_break_bonus"], 0.0)
            self.assertLessEqual(abs(slot["tie_break_bonus"]), 0.25)

    def test_confidence_labels_and_pills_on_card(self):
        self.scorer.ingest({"op": "charged", "foe_dex": 1, "t1": 12, "t2": 4,
                            "move_id": "POWER_WHIP", "move_source": "observed"})
        card = self.scorer.match_card()
        self.assertEqual(card["slots"][0]["confidence"], "observed")
        filler = card["slots"][1]
        expected = "prior-energy" if filler["probability"] >= 0.15 else "low-signal"
        self.assertEqual(filler["confidence"], expected)
        self.assertEqual(self.scorer.confidence_label("shield-ev", 0.01), "shield-ev")
        self.assertEqual(self.scorer.confidence_label("prior-energy", 0.01), "low-signal")
        self.assertEqual(self.scorer.confidence_label("prior-energy", 0.5), "prior-energy")
        self.assertEqual(self.scorer.confidence_label("observed", 0.0), "observed")
        # Cards carry the buff pills from move_buffs.json for buff moves.
        self.scorer.ingest({"op": "charged", "foe_dex": 1, "t1": 12, "t2": 4,
                            "move_id": "ACID_SPRAY", "move_source": "observed", "foe": "acid"})
        acid = self.scorer.match_card("acid")
        self.assertEqual(acid["slots"][0]["move_id"], "ACID_SPRAY")
        self.assertEqual(acid["slots"][0]["pills"], ["DEF-2"])
        self.assertIn("euclid", acid["slots"][0]["hud_threat"])

    def test_low_signal_and_shield_ev_slots(self):
        self.scorer.ingest({"op": "switch", "foe_dex": 1, "t1": 12, "t2": 4})
        self.scorer.ingest({"op": "shield", "foe_dex": 1, "t1": 12, "t2": 4, "decision": "use",
                            "ko_prob": 0.9, "move_id": "SEED_BOMB", "shield_ev": 0.9, "move_source": "shield-ev"})
        card = self.scorer.match_card()
        self.assertEqual(card["slots"][0]["move_id"], "SEED_BOMB")
        self.assertEqual(card["slots"][0]["confidence"], "shield-ev")
        self.assertEqual(card["slots"][0]["move_source"], "shield-ev")
        self.assertFalse(card["slots"][0]["pinned"])
        self.assertIn("shield-ev", card["badges"])
        # Generic fallback with a tiny posterior emits low-signal on prior slots.
        empty = ReplayScorer(priors=PvpPriors({"species_pools": {}, "species_priors": {},
                                               "moves_meta": {}, "aliases": {}}))
        empty.ingest({"op": "switch", "foe_dex": 1, "t1": 12, "t2": 4})
        empty.foes["1"].scorer = BayesianMoveScorer({f"MOVE_{i}": 0.10 for i in range(10)})
        low = empty.match_card()
        self.assertEqual(len(low["slots"]), 2)
        self.assertTrue(all(slot["confidence"] == "low-signal" for slot in low["slots"]))
        self.assertEqual(low["badges"], ["low-signal"])

    def test_replay_persists_telemetry_into_sqlite(self):
        with tempfile.TemporaryDirectory() as directory:
            database = Path(directory) / "pvp_store.sqlite"
            shutil.copyfile(DEFAULT_DB, database)
            log = Path(directory) / "rocket_pgrazor.jsonl"
            log.write_text(
                json.dumps({"msg": "[smart-battle] " + OBSERVED_BATTLE}) + "\n"
                + '[auto-rocket] {"combat":"rocket","phase":"grunt","op":"fast","foe_dex":74,"t1":5,"t2":6,"move_id":"ROCK_THROW"}\n'
                + json.dumps({"op": "switch", "foe_dex": 135, "t1": 13, "t2": 0}) + "\n",
                encoding="utf-8")
            scorer = replay.replay_paths([str(log)], db_path=str(database), session_id="test-session")
            self.assertGreaterEqual(len(scorer.telemetry), 3)
            self.assertEqual({row["source"] for row in scorer.telemetry}, {"smart-battle", "auto-rocket", "jsonl"})
            connection = sqlite3.connect(str(database))
            try:
                count, session = connection.execute(
                    "SELECT COUNT(*), MIN(session_id) FROM telemetry_events").fetchone()
            finally:
                connection.close()
            self.assertEqual(count, len(scorer.telemetry))
            self.assertEqual(session, "test-session")
            cards = scorer.cards()
            self.assertIn("135", cards)


if __name__ == "__main__":
    unittest.main()
