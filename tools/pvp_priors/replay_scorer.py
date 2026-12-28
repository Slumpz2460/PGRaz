#!/usr/bin/env python3
"""Replay scorer for PGRazor GBL and rocket telemetry.

Reads ``gbl_shield_swap.log`` / ``rocket_pgrazor.jsonl`` lines, extracts the inner JSON of
``[smart-battle]`` and ``[auto-rocket]`` records when they carry ``combat`` / ``phase`` fields,
updates the PvPoke-seeded ``BayesianMoveScorer`` and emits match-card slots with confidence
labels (``observed``, ``shield-ev``, ``prior-energy``, ``low-signal``).

Telemetry guards:
  * ``Switch`` rows only track the session/foe typing and never multiply move posteriors.
  * ``ShieldEV`` rows only update on ``decision=use`` or a real ``ko_prob`` change; repeated
    ``skip`` rows with ``bait_ratio=1.00`` are ignored.
  * ``move_source == "observed"`` slots stay pinned and get no tie-break bonus.
"""
from __future__ import annotations

import argparse
import json
import sqlite3
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from pvp_prior_loader import (  # noqa: E402
    BayesianMoveScorer, DEFAULT_BUFFS, DEFAULT_DB, DEFAULT_JSON, GENERIC_FALLBACK_KEY,
    PRIOR_FLOOR, PvpPriors, normalize_types,
)

CONFIDENCE_LABELS = ("observed", "shield-ev", "prior-energy", "low-signal")
LOW_SIGNAL_THRESHOLD = 0.15
MARKERS = ("[smart-battle]", "[auto-rocket]")
COMBAT_PHASE_KEYS = ("combat", "phase")
SWITCH_OPS = {"switch", "swap", "foe_switch", "foeswitch", "switch_tick", "switching"}
MOVE_OPS = {"fast", "charged", "move", "attack", "use_move", "usemove", "fast_move", "charged_move"}
SHIELD_OPS = {"shield", "shield_ev", "shieldev", "shield-ev", "shield_decision", "shieldev_update"}
TEXT_FIELDS = ("msg", "message", "text", "line", "detail", "payload", "data", "raw")
EPSILON = 1e-6


def _float_or_none(value):
    if value is None or isinstance(value, bool):
        return None
    try:
        return float(value)
    except (TypeError, ValueError):
        return None


def _text_values(record):
    for key in TEXT_FIELDS:
        value = record.get(key)
        if isinstance(value, str) and value:
            yield value
        elif isinstance(value, dict):
            yield json.dumps(value)


def extract_inner_json(text):
    """Inner JSON after ``[smart-battle]`` / ``[auto-rocket]`` when it has a combat/phase field."""
    if not isinstance(text, str):
        return None
    for marker in MARKERS:
        position = text.find(marker)
        if position < 0:
            continue
        tail = text[position + len(marker):]
        decoder = json.JSONDecoder()
        cursor = 0
        while True:
            start = tail.find("{", cursor)
            if start < 0:
                break
            try:
                value, end = decoder.raw_decode(tail, start)
            except json.JSONDecodeError:
                cursor = start + 1
                continue
            if isinstance(value, dict) and any(key in value for key in COMBAT_PHASE_KEYS):
                return value
            cursor = end
    return None


def extract_events(line):
    """Records from one JSONL/log line: the top-level JSON plus marker inner JSON when present."""
    if not isinstance(line, str):
        return []
    stripped = line.strip()
    if not stripped:
        return []
    events, record = [], None
    if stripped.startswith("{"):
        try:
            parsed = json.loads(stripped)
        except json.JSONDecodeError:
            parsed = None
        if isinstance(parsed, dict):
            record = parsed
            events.append(parsed)
            for text in _text_values(parsed):
                inner = extract_inner_json(text)
                if inner is not None:
                    events.append(inner)
            return events
    if any(marker in stripped for marker in MARKERS):
        inner = extract_inner_json(stripped)
        if inner is not None:
            events.append(inner)
    return events


def read_jsonl(path):
    with open(path, encoding="utf-8", errors="replace") as handle:
        for raw in handle:
            line = raw.rstrip("\n")
            for event in extract_events(line):
                yield event, line


class _Foe:
    __slots__ = ("scorer", "key", "dex", "types", "observed", "shield_candidates",
                 "last_ko_prob", "last_shield_signature", "energy", "switches")

    def __init__(self):
        self.scorer = None
        self.key = None
        self.dex = None
        self.types = None
        self.observed = []
        self.shield_candidates = []
        self.last_ko_prob = None
        self.last_shield_signature = None
        self.energy = None
        self.switches = 0


class ReplayScorer:
    """Streams replay records into per-foe Bayesian move posteriors."""

    def __init__(self, priors=None, session_id="replay"):
        self.priors = priors or PvpPriors.load()
        self.session_id = session_id
        self.foes = {}
        self.current = None
        self.session_types = None
        self.combat = None
        self.phase = None
        self.telemetry = []

    # ------------------------------------------------------------------ parsing

    @staticmethod
    def _types_from_event(event):
        types = event.get("types")
        if isinstance(types, (list, tuple)) and len(types) >= 1:
            return normalize_types(types[0], types[1] if len(types) > 1 else 0)
        if "t1" in event or "foe_t1" in event:
            return normalize_types(event.get("t1", event.get("foe_t1")),
                                   event.get("t2", event.get("foe_t2", 0)))
        key = event.get("species_key") or event.get("foe_species_key") or event.get("foe_key") or event.get("key")
        if isinstance(key, str) and "[" in key and "]" in key:
            body = key[key.find("[") + 1:key.find("]")]
            if "/" in body:
                first, second = body.split("/", 1)
                return normalize_types(first, second)
        return None

    @staticmethod
    def _dex_from_event(event):
        for name in ("foe_dex", "dex", "species_id", "pokemon_id"):
            value = event.get(name)
            if value is not None and str(value).isdigit():
                return int(value)
        key = event.get("species_key") or event.get("foe_species_key") or event.get("foe_key") or event.get("key")
        if isinstance(key, str):
            raw = key.strip()
            if raw.lower() in ("", "foe"):
                return None
            import re
            match = re.match(r"^dex:(\d+)", raw)
            if match:
                return int(match.group(1))
        return None

    def _foe_id(self, event):
        for name in ("foe", "foe_id", "opponent", "foe_dex", "dex", "foe_key", "foe_species_key", "species_key"):
            value = event.get(name)
            if value is not None and str(value).strip() != "":
                return str(value)
        return "foe"

    def _foe_for(self, event):
        foe_id = self._foe_id(event)
        foe = self.foes.get(foe_id)
        if foe is None:
            foe = self.foes[foe_id] = _Foe()
        self.current = foe_id
        types = self._types_from_event(event)
        if types and types[0] not in ("0", ""):
            self.session_types = types
        dex = self._dex_from_event(event)
        if dex is not None:
            foe.dex = dex
        key = event.get("species_key") or event.get("foe_species_key") or event.get("foe_key") or event.get("key")
        if not key and dex is not None:
            key = f"dex:{dex}"
        effective_types = types if (types and types[0] not in ("0", "")) else self.session_types
        if effective_types and effective_types[0] not in ("0", ""):
            foe.types = effective_types
            if dex is not None:
                self.priors.note_typing(dex, effective_types[0], effective_types[1])
        resolved = self.priors.resolve_species_key(key, session_types=self.session_types)
        if foe.scorer is None or foe.key != resolved:
            foe.key = resolved
            _, foe.scorer = self.priors.scorer_for(key, session_types=self.session_types)
        return foe

    # ------------------------------------------------------------------ telemetry

    def _record_telemetry(self, event, op, foe, raw_line, extra=None):
        row = {
            "session_id": self.session_id,
            "source": ("smart-battle" if "[smart-battle]" in raw_line else
                       "auto-rocket" if "[auto-rocket]" in raw_line else "jsonl"),
            "op": op,
            "species_key": foe.key if foe is not None else GENERIC_FALLBACK_KEY,
            "move_id": str(event.get("move_id") or event.get("move") or ""),
            "move_source": str(event.get("move_source") or event.get("source") or ""),
            "guessed": 1 if event.get("guessed") else 0,
            "energy": extra.get("energy") if extra else event.get("energy"),
            "shield_ev": extra.get("shield_ev") if extra else event.get("shield_ev"),
            "raw_line": raw_line,
        }
        self.telemetry.append(row)
        return row

    # -------------------------------------------------------------------- guards

    def _gate_shield(self, event, foe):
        """Accept ``ShieldEV`` rows on ``decision=use`` or a real ``ko_prob`` delta."""
        decision = str(event.get("decision") or "").strip().lower()
        ko = _float_or_none(event.get("ko_prob"))
        bait = _float_or_none(event.get("bait_ratio"))
        move_id = event.get("move_id") or event.get("move")
        signature = (decision, move_id, ko, bait)
        ko_changed = ko is not None and (foe.last_ko_prob is None or abs(ko - foe.last_ko_prob) > EPSILON)
        spam = decision == "skip" and bait is not None and abs(bait - 1.0) <= EPSILON
        if spam:
            if signature == foe.last_shield_signature:
                return False
            accepted = ko_changed
        elif decision == "use":
            accepted = True
        elif ko is not None:
            accepted = ko_changed
        else:
            accepted = False
        if accepted:
            foe.last_shield_signature = signature
        return accepted

    # --------------------------------------------------------------------- ingest

    def ingest(self, event, raw_line=""):
        """Apply one event.  Returns a small result dict describing what changed."""
        if not isinstance(event, dict):
            return {"op": "ignored", "posterior_mutated": False}
        if "combat" in event:
            self.combat = event.get("combat")
        if "phase" in event:
            self.phase = event.get("phase")
        op = str(event.get("op") or event.get("action") or event.get("type") or event.get("event") or "").strip().lower()
        if "switch" in op and op not in ("switching",):
            foe = self._foe_for(event)
            foe.switches += 1
            self._record_telemetry(event, "switch", foe, raw_line)
            return {"op": "switch", "foe": foe.key, "posterior_mutated": False}
        if op in SHIELD_OPS or ("decision" in event and not op):
            foe = self._foe_for(event)
            accepted = self._gate_shield(event, foe)
            move_id = event.get("move_id") or event.get("move")
            decision = str(event.get("decision") or "").strip().lower()
            if accepted:
                ko = _float_or_none(event.get("ko_prob"))
                if ko is not None:
                    foe.last_ko_prob = ko
                if move_id and decision == "use":
                    if move_id not in foe.observed and move_id not in foe.shield_candidates:
                        foe.shield_candidates.append(str(move_id))
                    if foe.scorer is not None:
                        foe.scorer.observe(str(move_id))
            self._record_telemetry(event, "shield", foe, raw_line,
                                   {"shield_ev": event.get("shield_ev", event.get("ko_prob"))})
            return {"op": "shield", "foe": foe.key, "accepted": accepted,
                    "posterior_mutated": bool(accepted and move_id and decision == "use")}
        if op in MOVE_OPS or "move_id" in event or "move" in event:
            foe = self._foe_for(event)
            move_id = event.get("move_id") or event.get("move") or event.get("charged_move") or event.get("fast_move")
            if move_id is None:
                return {"op": op or "move", "foe": foe.key, "posterior_mutated": False}
            move_id = str(move_id)
            source = str(event.get("move_source") or event.get("source") or "").strip().lower()
            if not source and event.get("guessed") is False:
                source = "observed"
            if foe.scorer is not None:
                foe.scorer.observe(move_id)
            if source == "observed":
                if move_id not in foe.observed:
                    foe.observed.append(move_id)
            elif source in ("shield-ev", "shield", "shield_ev", "inferred"):
                if move_id not in foe.observed and move_id not in foe.shield_candidates:
                    foe.shield_candidates.append(move_id)
            if "energy" in event:
                energy = event.get("energy")
                if isinstance(energy, (int, float)) and not isinstance(energy, bool):
                    foe.energy = int(energy)
            self._record_telemetry(event, op if op in MOVE_OPS else "move", foe, raw_line)
            return {"op": op if op in MOVE_OPS else "move", "foe": foe.key, "move_id": move_id,
                    "move_source": source, "posterior_mutated": True}
        if op:
            foe = self._foe_for(event) if any(k in event for k in ("species_key", "foe_key", "dex", "foe_dex", "types")) else None
            self._record_telemetry(event, op, foe, raw_line)
            return {"op": op, "foe": foe.key if foe else None, "posterior_mutated": False}
        return {"op": "ignored", "posterior_mutated": False}

    def ingest_line(self, line):
        results = []
        for event in extract_events(line):
            results.append(self.ingest(event, line))
        return results

    # ---------------------------------------------------------------- match card

    def confidence_label(self, move_source, probability=None, pinned=False):
        source = str(move_source or "").strip().lower()
        if pinned or source == "observed":
            return "observed"
        if source in ("shield-ev", "shield", "shield_ev", "inferred"):
            return "shield-ev"
        if probability is None or probability >= LOW_SIGNAL_THRESHOLD:
            return "prior-energy" if source in ("", "prior", "prior-energy", "prior_energy") else "low-signal"
        return "low-signal"

    def _current_foe(self, foe_id=None):
        if foe_id is not None:
            return self.foes.get(str(foe_id))
        if self.current is not None:
            return self.foes.get(self.current)
        return None

    def match_card(self, foe_id=None):
        """Match-card data: pinned observed slots, shield-ev slots, then prior-energy fills."""
        foe = self._current_foe(foe_id)
        if foe is None:
            return {"foe": None, "slots": [], "badges": [], "posterior": {}, "combat": self.combat, "phase": self.phase}
        posterior = foe.scorer.posterior() if foe.scorer is not None else {}
        slots, seen = [], set()

        def make_slot(move_id, source, pinned=False):
            probability = float(posterior.get(move_id, 0.0))
            return {
                "move_id": move_id,
                "probability": round(probability, 6),
                "move_source": source,
                "confidence": self.confidence_label(source, probability, pinned),
                "pinned": bool(pinned),
                "tie_break_bonus": 0.0 if source == "observed" else round(self.priors.tie_break_bonus(move_id, source), 6),
                "hud_threat": self.priors.hud_threat(move_id),
                "pills": self.priors.buff_pills(move_id),
            }

        for move_id in foe.observed:
            if len(slots) >= 2:
                break
            if move_id in seen:
                continue
            slots.append(make_slot(move_id, "observed", True))
            seen.add(move_id)
        for move_id in foe.shield_candidates:
            if len(slots) >= 2:
                break
            if move_id in seen:
                continue
            slots.append(make_slot(move_id, "shield-ev", False))
            seen.add(move_id)
        if len(slots) < 2:
            ranked = []
            for move_id, probability in posterior.items():
                if move_id in seen:
                    continue
                ranked.append((probability + self.priors.tie_break_bonus(move_id, "prior-energy"), probability, move_id))
            ranked.sort(key=lambda item: (-item[0], item[2]))
            for _, _, move_id in ranked:
                if len(slots) >= 2:
                    break
                slots.append(make_slot(move_id, "prior-energy", False))
                seen.add(move_id)
        badges = []
        for slot in slots:
            if slot["confidence"] not in badges:
                badges.append(slot["confidence"])
        return {
            "foe": foe.key,
            "slots": slots,
            "badges": badges,
            "posterior": {move: round(value, 6) for move, value in posterior.items()},
            "combat": self.combat,
            "phase": self.phase,
        }

    def cards(self):
        return {foe_id: self.match_card(foe_id) for foe_id in self.foes}

    def persist(self, db_path=DEFAULT_DB):
        """Append collected telemetry rows to ``telemetry_events`` in the SQLite store."""
        if not self.telemetry:
            return 0
        connection = sqlite3.connect(str(db_path))
        try:
            connection.executemany(
                "INSERT INTO telemetry_events (session_id, source, op, species_key, move_id, move_source,"
                " guessed, energy, shield_ev, raw_line) VALUES (?,?,?,?,?,?,?,?,?,?)",
                [(row["session_id"], row["source"], row["op"], row["species_key"], row["move_id"],
                  row["move_source"], row["guessed"], row["energy"], row["shield_ev"], row["raw_line"])
                 for row in self.telemetry])
            connection.commit()
        finally:
            connection.close()
        return len(self.telemetry)


def replay_paths(paths, db_path=None, session_id="replay"):
    """Score every JSONL/log path and return the replay scorer with all cards built."""
    scorer = ReplayScorer(session_id=session_id)
    for path in paths:
        for event, line in read_jsonl(path):
            scorer.ingest(event, line)
    if db_path:
        scorer.persist(db_path)
    return scorer


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("paths", nargs="*", help="gbl_shield_swap.log / rocket_pgrazor.jsonl files")
    parser.add_argument("--db", help="pvp_store.sqlite to load priors from and append telemetry to")
    parser.add_argument("--out", help="write the match-card JSON to this file")
    parser.add_argument("--session", default="replay")
    args = parser.parse_args(argv)
    priors = PvpPriors.load_db(args.db) if args.db and Path(args.db).is_file() else None
    scorer = ReplayScorer(priors=priors, session_id=args.session)
    for path in args.paths:
        for event, line in read_jsonl(path):
            scorer.ingest(event, line)
    if args.db and args.paths:
        scorer.persist(args.db)
    payload = {"cards": scorer.cards(), "telemetry": scorer.telemetry}
    text = json.dumps(payload, indent=2)
    if args.out:
        Path(args.out).write_text(text + "\n", encoding="utf-8")
    else:
        print(text)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
