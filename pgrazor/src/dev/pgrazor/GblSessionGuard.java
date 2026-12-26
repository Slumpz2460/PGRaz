package dev.pgrazor;

/**
 * Pure stale-session token rules shared by the HUD/tick reconciliation and host tests.
 * A Java session is only live while the native batch session is active with the same token.
 */
final class GblSessionGuard {
    private GblSessionGuard() {}

    static final String STALE_INACTIVE = "native_status_inactive";
    static final String STALE_MISMATCH = "stale_token_mismatch";

    /** Null when the Java token is current; otherwise the stop reason to log. */
    static String staleReason(boolean nativeActive, long nativeToken, long javaToken) {
        if (javaToken == 0) return null;
        if (!nativeActive) return STALE_INACTIVE;
        if (nativeToken != 0 && nativeToken != javaToken) return STALE_MISMATCH;
        return null;
    }

    static boolean sessionLive(boolean nativeActive, long nativeToken, long javaToken) {
        return javaToken != 0 && staleReason(nativeActive, nativeToken, javaToken) == null;
    }

    /** Non-essential HUD polling is skipped while a battle/charged-move window is active. */
    static boolean pollNonEssential(boolean combatOrCharged) {
        return !combatOrCharged;
    }

    /** Full/ready charged move (energy meets a known cost, or 33+ when costs are unknown). */
    static boolean chargedReady(int energy, int cost0, int cost1) {
        if (energy < 0) return false;
        if (cost0 > 0 && energy >= cost0) return true;
        if (cost1 > 0 && energy >= cost1) return true;
        return cost0 <= 0 && cost1 <= 0 && energy >= 33;
    }
}
