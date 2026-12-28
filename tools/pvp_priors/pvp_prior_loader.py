"""PvPoke prior loader, Bayesian move scorer and buff helpers for PGRazor.

The bundle under ``tools/pvp_priors`` holds one prior distribution over charged moves per
``dex:<id>[t1/t2]`` typing key plus a ``dex:<id>`` fallback.  ``pvp_store.sqlite`` holds the
same data as tables.  ``move_buffs.json`` adds move buff/debuff metadata (and an optional
``buff_moves`` override map).  Nothing in this module touches the network or the game.
"""
from __future__ import annotations

import json
import math
import re
import sqlite3
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEFAULT_JSON = HERE / "pvpoke_priors.json"
DEFAULT_DB = HERE / "pvp_store.sqlite"
DEFAULT_BUFFS = HERE / "move_buffs.json"

PRIOR_FLOOR = 1e-4
GENERIC_FALLBACK_KEY = "*"
OBSERVED_LIKELIHOOD = 6.0
TIE_BREAK_LIMIT = 0.25

TYPE_IDS = {
    "none": "0", "normal": "1", "fighting": "2", "flying": "3", "poison": "4",
    "ground": "5", "rock": "6", "bug": "7", "ghost": "8", "steel": "9",
    "fire": "10", "water": "11", "grass": "12", "electric": "13", "psychic": "14",
    "ice": "15", "dragon": "16", "dark": "17", "fairy": "18",
}
KEY_PATTERN = re.compile(r"^dex:(\d+)(?:\[(\d+)/(\d+)\])?$")


def _type_id(value):
    if value is None:
        return "0"
    text = str(value).strip().lower()
    if text in TYPE_IDS:
        return TYPE_IDS[text]
    if text.isdigit():
        return text
    return "0"


def normalize_types(t1, t2):
    """Two type ids as strings.  Missing or invalid entries become ``"0"``."""
    return _type_id(t1), _type_id(t2)


def _valid_typing(types):
    return bool(types) and len(types) == 2 and types[0] not in (None, "", "0") and types[1] not in (None, "")


class BayesianMoveScorer:
    """A move posterior seeded from a PvPoke prior with a floor (default ``1e-4``).

    ``observe`` multiplies the observed move's likelihood and re-applies the floor, so an
    off-meta coverage move never collapses to 0.000 and the distribution always sums to 1.
    """

    def __init__(self, prior=None, floor=PRIOR_FLOOR):
        self.floor = float(floor)
        self.observations = []
        self._posterior = self._floored(prior or {})

    def _floored(self, distribution):
        clean = {str(move): max(0.0, float(value)) for move, value in distribution.items()
                 if move is not None and value is not None}
        if not clean:
            return {}
        # Boost the clamped weight just enough that the following normalization still leaves
        # every move at or above the floor.
        boost = self.floor / max(1e-12, 1.0 - len(clean) * self.floor)
        for _ in range(8):
            total = sum(clean.values())
            if total <= 0.0:
                return {}
            clean = {move: value / total for move, value in clean.items()}
            below = [move for move, value in clean.items() if value < self.floor]
            if not below:
                break
            for move in below:
                clean[move] = boost
        total = sum(clean.values())
        return {move: value / total for move, value in clean.items()} if total > 0.0 else {}

    def observe(self, move_id, likelihood=OBSERVED_LIKELIHOOD):
        """Multiply one move's posterior weight and renormalize with the floor applied."""
        if not move_id:
            return dict(self._posterior)
        move_id = str(move_id)
        if not self._posterior:
            self._posterior = {move_id: 1.0}
        distribution = dict(self._posterior)
        distribution[move_id] = distribution.get(move_id, self.floor) * max(1.0, float(likelihood))
        self._posterior = self._floored(distribution)
        self.observations.append(move_id)
        return dict(self._posterior)

    def probability(self, move_id):
        return self._posterior.get(str(move_id), 0.0)

    def posterior(self):
        return dict(self._posterior)

    def ranked(self):
        return sorted(self._posterior.items(), key=lambda item: (-item[1], item[0]))


class PvpPriors:
    """PvPoke priors, move metadata and buff metadata loaded into memory."""

    def __init__(self, bundle, buffs=None, buff_overrides=None, source=None):
        self.source = source or bundle.get("source", "")
        self.species_pools = {str(k): list(v) for k, v in (bundle.get("species_pools") or {}).items()}
        self.species_priors = {str(k): {str(m): float(p) for m, p in (v or {}).items()}
                               for k, v in (bundle.get("species_priors") or {}).items()}
        self.moves_meta = {str(k): dict(v or {}) for k, v in (bundle.get("moves_meta") or {}).items()}
        self.aliases = {str(k).lower(): str(v) for k, v in (bundle.get("aliases") or {}).items()}
        self.buffs = {str(k): dict(v or {}) for k, v in (buffs or {}).items()}
        self.buff_overrides = {str(k): dict(v or {}) for k, v in (buff_overrides or {}).items()}
        self.last_valid_typing = None
        self._generic_prior = None

    # ------------------------------------------------------------------ loading

    @classmethod
    def load(cls, json_path=DEFAULT_JSON, buffs_path=DEFAULT_BUFFS, db_path=None,
             buff_moves=None, use_db=False):
        """Load the JSON bundle (or the SQLite store when ``use_db`` / ``json_path is None``)."""
        if use_db or json_path is None:
            return cls.load_db(db_path or DEFAULT_DB, buffs_path=buffs_path, buff_moves=buff_moves)
        bundle = json.loads(Path(json_path).read_text(encoding="utf-8"))
        if db_path is not None and Path(db_path).is_file():
            priors, moves = cls._read_db(db_path)
            if priors:
                bundle["species_priors"] = priors
                bundle.setdefault("species_pools", {key: [m for m, _ in sorted(dist.items(), key=lambda kv: (-kv[1], kv[0]))]
                                                    for key, dist in priors.items()})
            if moves:
                bundle["moves_meta"] = moves
        buffs, overrides = cls._read_buffs(buffs_path, buff_moves)
        return cls(bundle, buffs, overrides)

    @classmethod
    def load_db(cls, db_path=DEFAULT_DB, buffs_path=DEFAULT_BUFFS, buff_moves=None):
        """Load species priors and move metadata from ``pvp_store.sqlite``."""
        priors, moves = cls._read_db(db_path)
        bundle = {
            "source": f"sqlite:{Path(db_path).name}",
            "species_priors": priors,
            "species_pools": {key: [m for m, _ in sorted(dist.items(), key=lambda kv: (-kv[1], kv[0]))]
                              for key, dist in priors.items()},
            "moves_meta": moves,
            "aliases": {},
        }
        buffs, overrides = cls._read_buffs(buffs_path, buff_moves)
        return cls(bundle, buffs, overrides)

    @staticmethod
    def _read_db(db_path):
        priors, moves = {}, {}
        path = Path(db_path)
        if not path.is_file():
            return priors, moves
        connection = sqlite3.connect(str(path))
        try:
            for move_id, kind, turns, energy_cost, power, dpt, ept, euclid, dpe in connection.execute(
                    "SELECT move_id, kind, turns, energy_cost, power, dpt, ept, euclid, dpe FROM moves"):
                moves[str(move_id)] = {"kind": kind, "turns": int(turns), "energy_cost": int(energy_cost),
                                       "power": float(power), "dpt": float(dpt), "ept": float(ept),
                                       "euclid": float(euclid), "dpe": float(dpe)}
            for species_key, move_id, prior in connection.execute(
                    "SELECT species_key, move_id, prior FROM species_priors"):
                priors.setdefault(str(species_key), {})[str(move_id)] = float(prior)
        finally:
            connection.close()
        return priors, moves

    @staticmethod
    def _read_buffs(buffs_path, buff_moves=None):
        buffs, overrides = {}, {}
        if buffs_path is not None and Path(buffs_path).is_file():
            data = json.loads(Path(buffs_path).read_text(encoding="utf-8"))
            if isinstance(data, dict) and "buff_moves" in data:
                override = data.get("buff_moves")
                base = data.get("buffs") if isinstance(data.get("buffs"), dict) and "move_id" not in data else {
                    key: value for key, value in data.items() if key not in ("buff_moves", "buffs")}
                buffs = {str(k): dict(v or {}) for k, v in (base or {}).items()}
                if isinstance(override, dict):
                    overrides.update({str(k): dict(v or {}) for k, v in override.items()})
            elif isinstance(data, dict):
                buffs = {str(k): dict(v or {}) for k, v in data.items() if isinstance(v, dict)}
        if isinstance(buff_moves, dict):
            overrides.update({str(k): dict(v or {}) for k, v in buff_moves.items()})
        return buffs, overrides

    # -------------------------------------------------------------- key resolving

    def note_typing(self, dex, t1, t2):
        """Remember the session's last valid typing for ``0/0`` foes."""
        types = normalize_types(t1, t2)
        if _valid_typing(types):
            self.last_valid_typing = types
            return types
        return None

    def _session_types(self, session_types):
        if session_types is not None:
            types = normalize_types(*session_types) if len(tuple(session_types)) >= 2 else ("0", "0")
            if _valid_typing(types):
                return types
        return self.last_valid_typing if _valid_typing(self.last_valid_typing) else None

    def resolve_species_key(self, key, session_types=None):
        """Resolve ``dex:<id>[t1/t2]`` -> ``dex:<id>`` -> ``*`` generic fallback.

        A ``0/0`` typing (or a key without brackets) inherits the session's last valid typing
        when one exists, so typed rows are tried first and the base row is the fallback.
        """
        if key is None:
            return GENERIC_FALLBACK_KEY
        raw = str(key).strip()
        if raw.lower() in self.aliases:
            raw = self.aliases[raw.lower()]
        if raw.isdigit():
            raw = f"dex:{raw}"
        match = KEY_PATTERN.match(raw)
        if not match:
            return raw if (raw in self.species_priors or raw in self.species_pools) else GENERIC_FALLBACK_KEY
        dex = match.group(1)
        typed = normalize_types(match.group(2), match.group(3)) if match.group(2) is not None else ("0", "0")
        if not _valid_typing(typed):
            typed = self._session_types(session_types)
        candidates = []
        if typed and _valid_typing(typed):
            candidates.append(f"dex:{dex}[{typed[0]}/{typed[1]}]")
        candidates.append(f"dex:{dex}")
        for candidate in candidates:
            if candidate in self.species_priors or candidate in self.species_pools:
                return candidate
        return GENERIC_FALLBACK_KEY

    def generic_prior(self):
        """Score-weighted generic fallback prior across every species row."""
        if self._generic_prior is not None:
            return self._generic_prior
        totals = {}
        for distribution in self.species_priors.values():
            for move_id, probability in distribution.items():
                totals[move_id] = totals.get(move_id, 0.0) + max(0.0, float(probability))
        if not totals:
            for pool in self.species_pools.values():
                for move_id in pool:
                    totals[move_id] = totals.get(move_id, 0.0) + 1.0
        scorer = BayesianMoveScorer(totals, floor=PRIOR_FLOOR)
        self._generic_prior = scorer.posterior()
        return self._generic_prior

    def pool_for(self, key, session_types=None):
        resolved = self.resolve_species_key(key, session_types)
        if resolved in self.species_pools:
            return list(self.species_pools[resolved])
        if resolved in self.species_priors:
            return [move for move, _ in sorted(self.species_priors[resolved].items(), key=lambda kv: (-kv[1], kv[0]))]
        pool = []
        for moves in self.species_pools.values():
            for move_id in moves:
                if move_id not in pool:
                    pool.append(move_id)
        return pool

    def prior_for(self, key, session_types=None):
        """Return ``(resolved_key, prior)`` for a foe key."""
        resolved = self.resolve_species_key(key, session_types)
        if resolved == GENERIC_FALLBACK_KEY:
            return resolved, dict(self.generic_prior())
        distribution = self.species_priors.get(resolved)
        if not distribution and resolved in self.species_pools:
            distribution = {move: 1.0 for move in self.species_pools[resolved]}
        if not distribution:
            return GENERIC_FALLBACK_KEY, dict(self.generic_prior())
        return resolved, dict(distribution)

    def scorer_for(self, key, session_types=None):
        """Return ``(resolved_key, BayesianMoveScorer)`` seeded from the prior with the floor."""
        resolved, prior = self.prior_for(key, session_types)
        return resolved, BayesianMoveScorer(prior, floor=PRIOR_FLOOR)

    # --------------------------------------------------------------- move metadata

    def hud_threat(self, move_id):
        """HUD threat hint separated from tie-break fields: ``euclid`` and ``ept``."""
        meta = self.moves_meta.get(str(move_id))
        if not meta:
            return {"euclid": 0.0, "ept": 0.0, "kind": None}
        dpt = float(meta.get("dpt") or 0.0)
        ept = float(meta.get("ept") or 0.0)
        euclid = meta.get("euclid")
        if euclid in (None, 0, 0.0) and (dpt or ept):
            euclid = math.hypot(dpt, ept)
        return {"euclid": round(float(euclid or 0.0), 4), "ept": round(ept, 4), "kind": meta.get("kind")}

    def buff_info(self, move_id):
        """Buff metadata for a move with an optional ``buff_moves`` override applied."""
        move_id = str(move_id)
        info = dict(self.buffs.get(move_id, {}))
        override = self.buff_overrides.get(move_id)
        if override:
            info.update(override)
        return info

    @staticmethod
    def _buff_pressure(info):
        if not info:
            return 0.0
        target = str(info.get("buff_target") or "self").lower()
        atk = float(info.get("expected_atk_delta") or 0.0)
        defense = float(info.get("expected_def_delta") or 0.0)
        raw = atk + defense
        pressure = -raw if target == "opponent" else raw
        return max(-3.0, min(3.0, pressure))

    def buff_pills(self, move_id):
        """Compact buff/debuff pills for the match card, for example ``ATK+2 12%`` and ``DEF-2``."""
        info = self.buff_info(move_id)
        if not info:
            return []
        pills = []
        buffs = info.get("buffs")
        chance = info.get("buff_apply_chance", 1.0)
        try:
            chance = float(chance)
        except (TypeError, ValueError):
            chance = 1.0
        if isinstance(buffs, (list, tuple)) and len(buffs) >= 2:
            deltas = (("ATK", buffs[0]), ("DEF", buffs[1]))
        else:
            deltas = (("ATK", self._signed_delta(info.get("expected_atk_delta"))),
                      ("DEF", self._signed_delta(info.get("expected_def_delta"))))
        for label, value in deltas:
            try:
                value = int(value or 0)
            except (TypeError, ValueError):
                value = 0
            if value == 0:
                continue
            suffix = f" {int(round(chance * 100))}%" if 0.0 < chance < 1.0 else ""
            pills.append(f"{label}{'+' if value > 0 else ''}{value}{suffix}")
        hint = info.get("hint")
        if isinstance(hint, str) and hint.strip():
            pills.append(hint.strip().upper())
        return pills

    @staticmethod
    def _signed_delta(value):
        try:
            value = float(value or 0.0)
        except (TypeError, ValueError):
            return 0
        return int(round(value)) if abs(value) >= 1.0 else (1 if value > 0 else -1 if value < 0 else 0)

    def tie_break_bonus(self, move_id, move_source="prior-energy"):
        """Bounded bonus using ``dpe``, ``energy_cost`` and buffs.  Always 0 for observed slots."""
        source = str(move_source or "").strip().lower()
        if source == "observed":
            return 0.0
        meta = self.moves_meta.get(str(move_id), {})
        try:
            dpe = float(meta.get("dpe") or 0.0)
            energy_cost = float(meta.get("energy_cost") or 0.0)
        except (TypeError, ValueError):
            dpe, energy_cost = 0.0, 0.0
        bonus = 0.02 * min(max(dpe, 0.0), 3.0) + 0.0005 * min(max(energy_cost, 0.0), 80.0)
        bonus += 0.02 * self._buff_pressure(self.buff_info(move_id))
        return round(max(-TIE_BREAK_LIMIT, min(TIE_BREAK_LIMIT, bonus)), 6)
