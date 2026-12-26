package dev.pgrazor;

/**
 * Pure Auto PvP / Batch GBL team-selection option builder. The UI checkboxes/selectors
 * feed these values directly into the native session start (no hardcoded overrides):
 * auto-pick off, a pinned party slot (1..3), or a pinned party name all preserve the
 * pre-selected league/party in the runner.
 */
final class GblTeamOptions {
    private GblTeamOptions() {}

    private static final String[] LEAGUE_KEYS = {"auto", "great", "ultra", "master", "cup"};

    static boolean teamPinned(boolean autoPick, int slot, String name) {
        return !autoPick || (slot >= 1 && slot <= 3) || (name != null && !name.trim().isEmpty());
    }

    static String pinReason(boolean autoPick, int slot, String name) {
        if (!autoPick) return "auto-pick off";
        if (slot >= 1 && slot <= 3) return "party slot pinned";
        if (name != null && !name.trim().isEmpty()) return "party name pinned";
        return "auto";
    }

    static String jsonEscape(String value) {
        if (value == null) return "";
        return value.replace("\\", "\\\\").replace("\"", "\\\"");
    }

    /** Builds the exact options JSON parsed by batch_gbl.cpp / set_league_config. */
    static String buildOptions(boolean shield, boolean customDay6Set5, int customDay6Set5Wins,
                               int leagueTab, int teamSlot, String teamName, boolean autoTeam) {
        final int tab = Math.max(0, Math.min(LEAGUE_KEYS.length - 1, leagueTab));
        final int slot = Math.max(0, Math.min(3, teamSlot));
        String name = teamName == null ? "" : teamName;
        if (name.length() > 64) name = name.substring(0, 64);
        final int wins = customDay6Set5 ? Math.max(0, Math.min(5, customDay6Set5Wins)) : 0;
        final int losses = customDay6Set5 ? 5 - wins : 5;
        return "{\"shield\":" + (shield ? 1 : 0)
                + ",\"day6_set5_wins\":" + wins
                + ",\"day6_set5_losses\":" + losses
                + ",\"league\":\"" + LEAGUE_KEYS[tab] + "\""
                + ",\"team_slot\":" + slot
                + ",\"team_name\":\"" + jsonEscape(name) + "\""
                + ",\"auto_team\":" + (autoTeam ? 1 : 0) + "}";
    }
}
