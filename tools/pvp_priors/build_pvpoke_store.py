import json
import math
import sqlite3
from pathlib import Path

SRC = Path("/sdcard/Download/pvpoke_useful")
OUT_JSON = Path.home() / "pgraz_pvplogs/pvpoke_priors.json"
OUT_DB = Path.home() / "pgraz_pvplogs/pvp_store.sqlite"

TYPE_TO_ID = {
    "none": "0", "normal": "1", "fighting": "2", "flying": "3", "poison": "4",
    "ground": "5", "rock": "6", "bug": "7", "ghost": "8", "steel": "9",
    "fire": "10", "water": "11", "grass": "12", "electric": "13", "psychic": "14",
    "ice": "15", "dragon": "16", "dark": "17", "fairy": "18",
}

pokemon_raw = json.loads((SRC / "gamemaster/pokemon.json").read_text(encoding="utf-8"))
moves_raw = json.loads((SRC / "gamemaster/moves.json").read_text(encoding="utf-8"))
rankings_1500 = json.loads(
    (SRC / "rankings/all/overall/rankings-1500.json").read_text(encoding="utf-8")
)

moves_meta = {}
for m in moves_raw:
    mid = m.get("moveId")
    if not mid:
        continue
    energy = abs(int(m.get("energy", 0) or 0))
    power = float(m.get("power", 0) or 0)
    turns = max(1, int(m.get("cooldown", 500) or 500) // 500)
    gain = float(m.get("energyGain", 0) or 0)
    is_fast = gain > 0 or (energy == 0 and mid.endswith("_FAST"))
    if is_fast:
        dpt = power / turns
        ept = gain / turns
        moves_meta[mid] = {
            "kind": "fast", "turns": turns,
            "dpt": round(dpt, 4), "ept": round(ept, 4),
            "euclid": round(math.hypot(dpt, ept), 4),
            "energy_cost": 0, "power": power, "dpe": 0.0,
        }
    else:
        dpe = (power / energy) if energy > 0 else 0.0
        moves_meta[mid] = {
            "kind": "charged", "turns": turns,
            "dpt": 0.0, "ept": 0.0, "euclid": 0.0,
            "energy_cost": energy, "power": power, "dpe": round(dpe, 4),
        }

rank_by_id = {e["speciesId"]: e for e in rankings_1500 if e.get("speciesId")}
species_pools, species_priors, aliases = {}, {}, {}
dex_seen_non_shadow = set()

for p in pokemon_raw:
    sid, dex = p.get("speciesId"), p.get("dex")
    charged = list(p.get("chargedMoves") or [])
    if not sid or dex is None or not charged:
        continue
    types = [t.lower() for t in (p.get("types") or [])]
    t1 = TYPE_TO_ID.get(types[0] if types else "none", "0")
    t2 = TYPE_TO_ID.get(types[1] if len(types) > 1 else "none", "0")
    typed_key = f"dex:{dex}[{t1}/{t2}]"
    dex_key = f"dex:{dex}"

    recommended = set(rank_by_id.get(sid, {}).get("moveset") or [])
    weights = {}
    for mid in charged:
        dpe = moves_meta.get(mid, {}).get("dpe", 1.0)
        base = 2.0 if mid in recommended else 1.0
        weights[mid] = max(1e-4, base * (0.5 + 0.5 * min(dpe, 3.0)))
    total = sum(weights.values()) or 1.0
    norm = {k: round(v / total, 6) for k, v in weights.items()}

    species_pools.setdefault(typed_key, charged)
    species_priors.setdefault(typed_key, norm)

    is_shadow = sid.lower().endswith("_shadow")
    if dex_key not in species_pools or (not is_shadow and dex_key not in dex_seen_non_shadow):
        species_pools[dex_key] = charged
        species_priors[dex_key] = norm
        if not is_shadow:
            dex_seen_non_shadow.add(dex_key)

    aliases[sid.lower()] = typed_key

bundle = {
    "source": "pvpoke_useful (gamemaster + rankings/all/overall/rankings-1500.json)",
    "species_pools": species_pools,
    "species_priors": species_priors,
    "move_energy_costs": {
        k: v["energy_cost"] for k, v in moves_meta.items()
        if v["kind"] == "charged" and v["energy_cost"] > 0
    },
    "moves_meta": moves_meta,
    "aliases": aliases,
}
OUT_JSON.write_text(json.dumps(bundle, indent=2) + "\n", encoding="utf-8")

conn = sqlite3.connect(OUT_DB)
cur = conn.cursor()
cur.executescript("""
    CREATE TABLE IF NOT EXISTS moves (
        move_id TEXT PRIMARY KEY, kind TEXT NOT NULL, turns INTEGER NOT NULL,
        energy_cost INTEGER NOT NULL, power REAL NOT NULL,
        dpt REAL NOT NULL, ept REAL NOT NULL, euclid REAL NOT NULL, dpe REAL NOT NULL
    );
    CREATE TABLE IF NOT EXISTS species_priors (
        species_key TEXT NOT NULL, move_id TEXT NOT NULL, prior REAL NOT NULL,
        PRIMARY KEY (species_key, move_id)
    );
    CREATE TABLE IF NOT EXISTS telemetry_events (
        id INTEGER PRIMARY KEY AUTOINCREMENT, session_id TEXT NOT NULL,
        source TEXT NOT NULL, op TEXT NOT NULL, species_key TEXT NOT NULL,
        move_id TEXT NOT NULL, move_source TEXT NOT NULL, guessed INTEGER NOT NULL,
        energy INTEGER, shield_ev REAL, raw_line TEXT NOT NULL
    );
""")
cur.executemany(
    "INSERT OR REPLACE INTO moves VALUES (?,?,?,?,?,?,?,?,?)",
    [(m, v["kind"], v["turns"], v["energy_cost"], v["power"], v["dpt"], v["ept"], v["euclid"], v["dpe"])
     for m, v in moves_meta.items()],
)
cur.executemany(
    "INSERT OR REPLACE INTO species_priors VALUES (?,?,?)",
    [(sk, mid, pr) for sk, dist in species_priors.items() for mid, pr in dist.items()],
)
conn.commit()
conn.close()
print(f"Wrote {OUT_JSON} ({len(species_pools)} keys) and {OUT_DB}")
