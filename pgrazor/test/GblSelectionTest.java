package dev.pgrazor;

/** Host checks for stale-token guards and UI->native Auto PvP option propagation. */
public final class GblSelectionTest {
    public static void main(String[] args) {
        int failures = 0;
        // Stale session token guard.
        if (GblSessionGuard.staleReason(false, 0, 55) == null
                || !GblSessionGuard.STALE_INACTIVE.equals(GblSessionGuard.staleReason(false, 0, 55))) {
            System.out.println("FAIL inactive native session must clear stale Java token");
            failures++;
        }
        if (!GblSessionGuard.staleReason(true, 66, 55).equals(GblSessionGuard.STALE_MISMATCH)) {
            System.out.println("FAIL mismatched native token must clear stale Java token");
            failures++;
        }
        if (GblSessionGuard.staleReason(true, 55, 55) != null
                || !GblSessionGuard.sessionLive(true, 55, 55)) {
            System.out.println("FAIL matching active token must stay live");
            failures++;
        }
        if (GblSessionGuard.staleReason(true, 0, 0) != null || GblSessionGuard.sessionLive(true, 55, 0)) {
            System.out.println("FAIL idle Java session must not be running");
            failures++;
        }
        if (!GblSessionGuard.pollNonEssential(false) || GblSessionGuard.pollNonEssential(true)) {
            System.out.println("FAIL non-essential polling must pause in combat");
            failures++;
        }
        if (!GblSessionGuard.chargedReady(40, 35, 60) || !GblSessionGuard.chargedReady(100, 65, 55)
                || !GblSessionGuard.chargedReady(33, 0, 0) || GblSessionGuard.chargedReady(34, 35, 60)
                || GblSessionGuard.chargedReady(32, 0, 0) || GblSessionGuard.chargedReady(-1, 35, 60)) {
            System.out.println("FAIL full-charge energy detection");
            failures++;
        }

        // Team prefs -> options JSON propagation with zero hardcoded overrides.
        String pinnedOff = GblTeamOptions.buildOptions(true, true, 3, 2, 0, "\"Pika\"", false);
        if (!pinnedOff.contains("\"auto_team\":0") || !pinnedOff.contains("\"league\":\"ultra\"")
                || !pinnedOff.contains("\"team_slot\":0") || !pinnedOff.contains("\"team_name\":\"\\\"Pika\\\"\"")
                || !pinnedOff.contains("\"day6_set5_wins\":3") || !pinnedOff.contains("\"day6_set5_losses\":2")) {
            System.out.println("FAIL auto-pick off options: " + pinnedOff);
            failures++;
        }
        String pinnedSlot = GblTeamOptions.buildOptions(false, false, 0, 4, 2, "Spark", true);
        if (!pinnedSlot.contains("\"auto_team\":1") || !pinnedSlot.contains("\"team_slot\":2")
                || !pinnedSlot.contains("\"team_name\":\"Spark\"") || !pinnedSlot.contains("\"league\":\"cup\"")
                || !pinnedSlot.contains("\"shield\":0")) {
            System.out.println("FAIL pinned slot options: " + pinnedSlot);
            failures++;
        }
        String pinnedName = GblTeamOptions.buildOptions(true, false, 0, 0, 3, "Dragonite", true);
        if (!GblTeamOptions.teamPinned(false, 0, "")
                || !GblTeamOptions.teamPinned(true, 2, "")
                || !GblTeamOptions.teamPinned(true, 0, "Dragonite")) {
            System.out.println("FAIL pinned detection");
            failures++;
        }
        if (GblTeamOptions.teamPinned(true, 0, "  ") || GblTeamOptions.teamPinned(true, 0, "")) {
            System.out.println("FAIL unpinned auto team must stay auto");
            failures++;
        }
        if (!"auto-pick off".equals(GblTeamOptions.pinReason(false, 0, ""))
                || !"party slot pinned".equals(GblTeamOptions.pinReason(true, 1, ""))
                || !"party name pinned".equals(GblTeamOptions.pinReason(true, 0, "Dragonite"))
                || !"auto".equals(GblTeamOptions.pinReason(true, 0, ""))) {
            System.out.println("FAIL pin reasons");
            failures++;
        }
        if (!pinnedName.contains("\"team_slot\":3") || !pinnedName.contains("\"team_name\":\"Dragonite\"")) {
            System.out.println("FAIL pinned name options: " + pinnedName);
            failures++;
        }
        if (failures > 0) {
            System.out.println("GblSelectionTest: " + failures + " failure(s)");
            System.exit(1);
        }
        System.out.println("GblSelectionTest: OK");
    }
}
