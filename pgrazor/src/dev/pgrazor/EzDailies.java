package dev.pgrazor;

import android.os.SystemClock;
import java.util.Locale;
import java.util.Properties;
import org.json.JSONObject;

/**
 * EZ Button Dailies: one tap runs the chosen daily tasks in turn. The free Shop box, Buddy hearts, the
 * free Mega Evolution, the free Raid Pass and the research stamp are native steps (native/dailies.cpp,
 * command "D1|token|step|options|latitude|longitude" in transport slot 12); gifts reuse
 * {@link GiftBatchSettings} and the daily Route reuses the game Routes walker for one Route. Each step
 * reports done, skipped or an error, and the list moves on. Steps the game itself limits are checked
 * by the native side each time; the gifts and Route steps are remembered as done for the day. The
 * incense step runs last: native step 7 uses today's Daily Adventure Incense (skipped when there is
 * none), then {@link OneShotAutomation} walks the incense session for as long as the incense lasts.
 */
public final class EzDailies {
    private EzDailies() {}

    /** The tasks, in the order they run. native: the dailies.cpp step number, 0 for a Java-side step. */
    public enum Step {
        BOX("Free Shop box", 1), GIFTS("Send & open gifts", 0), BUDDY("Buddy hearts", 2), MEGA("Free Mega Evolution", 3),
        RAID("Free Raid Pass", 4), STAMP("Research stamp", 5), ROUTE("Daily Route", 0), LEADER("Team Leader training", 6),
        INCENSE("Daily Incense walk", 7);
        public final String label; final int nativeStep;
        Step(String label, int nativeStep) { this.label = label; this.nativeStep = nativeStep; }
        public String title() { return I18n.t("ezd_step_" + name().toLowerCase(Locale.ROOT)); }
        int bit() { return 1 << ordinal(); }
    }
    public static final int ALL = (1 << Step.values().length) - 1;
    /** The order the steps run and are listed in (bits stay by declaration, so saved choices keep their meaning). */
    public static final Step[] ORDER = {Step.BOX, Step.GIFTS, Step.BUDDY, Step.MEGA, Step.RAID, Step.STAMP, Step.LEADER, Step.ROUTE, Step.INCENSE};
    /** Buddy: treat, play, snapshot and the snapshot's Smeargle photobomb; 16 cycles through the tagged buddies. */
    private static final int BUDDY_OPTIONS = 1 | 2 | 4 | 8, BUDDY_CYCLE = 16;
    public static final String DEFAULT_BUDDY_TAG = "buddy";
    private static final long NATIVE_LIMIT_MS = 200000, LEADER_LIMIT_MS = 660000, ROUTE_LIST_MS = 90000, ROUTE_MAP_WAIT_MS = 300000, ROUTE_LIMIT_MS = 3 * 3600000L;

    private static final Object LOCK = new Object();
    private static int steps = ALL;
    private static final DailyProgress progress = new DailyProgress();
    // A long run can span midnight. Each label belongs to the day that step finished.
    private static final String[] resultDays = new String[Step.values().length];
    private static String statusDay = "";
    private static boolean running;
    private static long token = System.currentTimeMillis(), since;
    private static int queue, current = -1;
    private static boolean started;  // the current step's work was handed out
    private static boolean walkingRoute;
    /** Incense step: when the incense ends (elapsedRealtime; 0 until the native side has it going), its
     *  length in seconds when reported, and whether the walk was started. */
    private static long incenseUntil;
    private static int incenseSeconds;
    private static boolean incenseWalkStarted;
    private static boolean autoBird;
    /** The walk's heading, from the Daily Incense Session; NaN walks the way the player faces. */
    private static double incenseHeading = Double.NaN;
    private static long routeBegan;
    private static boolean giftRetried;  // the gift pass was cut off once and started again
    private static boolean again;  // this run repeats steps already done today  // the Route step found a Route and is walking it
    private static String message = I18n.t("ezd_status_not_running");
    private static boolean buddyCycle;
    private static String buddyTag = DEFAULT_BUDDY_TAG;
    private static final String[] results = new String[Step.values().length];
    private static final boolean[] failed = new boolean[Step.values().length];

    public static int steps() { synchronized (LOCK) { return steps; } }
    /** Buddy hearts also swaps through each Pokémon with {@link #buddyTag()}, up to 20 swaps. */
    public static boolean buddyCycle() { synchronized (LOCK) { return buddyCycle; } }
    public static String buddyTag() { synchronized (LOCK) { return buddyTag; } }
    public static void setBuddyCycle(boolean on) { synchronized (LOCK) { buddyCycle = on; } Control.saveSettings(); }
    /** Throws IllegalArgumentException with a message for the user when the tag is not usable. */
    public static void setBuddyTag(String tag) {
        String clean = GymAutomationPreferences.normalizedTag(tag);
        synchronized (LOCK) { buddyTag = clean; }
        Control.saveSettings();
    }
    public static boolean running() { synchronized (LOCK) { return running; } }
    /** True while the Team Leader training step runs. */
    public static boolean trainingRunning() { synchronized (LOCK) { return running && current == Step.LEADER.ordinal(); } }
    /** True while the Daily Route step runs. */
    public static boolean routeRunning() { synchronized (LOCK) { return running && current == Step.ROUTE.ordinal(); } }
    public static String status() {
        synchronized (LOCK) { return running || statusDay.equals(today()) ? message : I18n.t("ezd_status_not_running"); }
    }
    public static String result(Step step) {
        synchronized (LOCK) {
            String day = today();
            int i = step.ordinal();
            if (day.isEmpty()) return "";
            if (day.equals(resultDays[i])) return results[i];
            return progress.isDone(AccountProfiles.currentId(), day, step.bit()) ? I18n.t("ezd_status_done_today") : "";
        }
    }
    private static void record(Step step, String text, String day) {
        results[step.ordinal()] = text;
        resultDays[step.ordinal()] = day;
    }
    private static void clearResults() {
        java.util.Arrays.fill(results, null);
        java.util.Arrays.fill(resultDays, null);
        java.util.Arrays.fill(failed, false);
        statusDay = "";
    }

    public static void read(Properties p) {
        synchronized (LOCK) {
            try { int n = Integer.parseInt(p.getProperty("ezDailiesSteps", String.valueOf(ALL))); steps = n >= 0 && n <= ALL ? n : ALL; }
            catch (NumberFormatException invalid) { steps = ALL; }
            // A location fix may arrive after load. Keep other days and profiles until then.
            progress.read(p.getProperty("ezDailiesDoneBy", ""), ALL);
            buddyCycle = Boolean.parseBoolean(p.getProperty("ezBuddyCycle", "false"));
            try { buddyTag = GymAutomationPreferences.normalizedTag(p.getProperty("ezBuddyTag", DEFAULT_BUDDY_TAG)); }
            catch (IllegalArgumentException invalid) { buddyTag = DEFAULT_BUDDY_TAG; }
        }
    }
    public static void write(Properties p) {
        synchronized (LOCK) {
            p.setProperty("ezDailiesSteps", String.valueOf(steps));
            p.setProperty("ezDailiesDoneBy", progress.serialize());
            p.setProperty("ezBuddyCycle", String.valueOf(buddyCycle));
            p.setProperty("ezBuddyTag", buddyTag);
        }
    }

    private static String today() {
        if (!Control.locationKnown()) return "";
        return DailyProgress.localDay(Control.currentLatitude(), Control.currentLongitude(), System.currentTimeMillis());
    }

    public static void start(int mask) { start(mask, Control.incenseBirdAuto()); }
    static void start(int mask, boolean birds) { start(mask, Double.NaN, true, birds); }
    /** The Daily Incense Session: only the incense step, walking {@code heading}; the EZ Dailies choice is kept. */
    public static void startIncense(double heading) { start(Step.INCENSE.bit(), heading, false, Control.incenseBirdAuto()); }
    private static void start(int mask, double heading, boolean remember, boolean birds) {
        if ((mask & ALL) == 0) throw new IllegalArgumentException(I18n.t("ezd_choose_one"));
        if (!Control.automationReady()) throw new IllegalStateException(I18n.t("ezd_wait_ready"));
        if (MultiAccount.blocks(MultiAccount.Kind.DAILIES) || AutoRaid.running() || AutoRocket.running() || AutoMax.running() || AutoGym.running() || StampRally.running() || OneShotAutomation.enabled()
            || GiftBatchSettings.running()||Friends.running()||Trade.running() || BatchEvolutionSettings.enabled() || ShundoSniper.active() || GymAutomationSettings.running())
            throw new IllegalStateException(I18n.t("ezd_stop_first"));
        synchronized (LOCK) {
            if (running) return;
            if (remember) steps = mask & ALL;
            autoBird = birds;
            queue = mask & ALL; current = -1; started = false; token++; running = true; giftRetried = false; incenseHeading = heading;
            // Only steps already done today ticked: the user wants them again, so run them anyway.
            int done = progress.mask(AccountProfiles.currentId(), today());
            again = (queue & done) == queue;
            clearResults();
            message = I18n.t("ezd_status_starting");
        }
        Control.saveSettings();
        Control.event("ez-dailies-session", "Started");
    }

    public static void stop() {
        Step step;
        synchronized (LOCK) {
            if (!running) return;
            step = current >= 0 ? Step.values()[current] : null;
            statusDay = today();
            if (step != null) record(step, I18n.t("ezd_status_stopped"), statusDay);
            running = false; current = -1; token++; message = I18n.t("ezd_status_stopped");
        }
        // Outside LOCK: these take their own locks.
        if (step == Step.GIFTS) GiftBatchSettings.stop();
        if (step == Step.INCENSE && OneShotAutomation.incenseRunning()) OneShotAutomation.stopIncense();
        if (step == Step.ROUTE) { Control.setGameRoutesPlanning(false); if (Control.gameRoutesRunning()) Control.stopGameRoutes(); }
    }

    public static void reset() { synchronized (LOCK) { running = false; current = -1; token++; message = I18n.t("ezd_status_not_running"); } }
    /** A different game account is coming (after a restart): its done record is kept by account id. */
    public static void accountChanged() { synchronized (LOCK) { clearResults(); message = I18n.t("ezd_status_not_running"); } }

    public static boolean canResetProgress() {
        synchronized (LOCK) { return !running && !MultiAccount.running() && !today().isEmpty(); }
    }
    public static void resetProgress() {
        synchronized (LOCK) {
            if (running || MultiAccount.running()) return;
            String day = today();
            if (day.isEmpty()) return;
            progress.reset(AccountProfiles.currentId(), day);
            clearResults();
            statusDay = day;
            message = I18n.t("ezd_record_cleared");
        }
        Control.saveSettings();
        Control.event("ez-dailies-session", "Local daily record cleared for today");
    }

    /** The slot-12 command while a native step runs, else null. */
    public static String config() {
        synchronized (LOCK) {
            if (!running || current < 0 || !started) return null;
            Step s = Step.values()[current];
            if (s.nativeStep == 0 || (s == Step.INCENSE && incenseUntil > 0)) return null;
            boolean cycle = s == Step.BUDDY && buddyCycle;
            return "D1|" + token + "|" + s.nativeStep + "|" + (s == Step.BUDDY ? BUDDY_OPTIONS | (cycle ? BUDDY_CYCLE : 0) : 0) + "|"
                + String.format(Locale.US, "%.6f", Control.currentLatitude()) + "|" + String.format(Locale.US, "%.6f", Control.currentLongitude())
                + (cycle ? "|" + buddyTag : "");
        }
    }

    /** Native step results: {token, step, phase running|done|skipped|error|stopped|info, message}. */
    public static void publish(String detail) {
        try {
            JSONObject event = new JSONObject(detail);
            long received = Long.parseLong(event.getString("token"));
            String phase = event.optString("phase", "");
            if (event.has("detail")) return;  // diagnostics only go to the log
            synchronized (LOCK) {
                if (!running || received != token || current < 0) return;
                Step s = Step.values()[current];
                if (event.optInt("step") != s.nativeStep) return;
                String text = event.optString("message", "");
                if ("running".equals(phase)) { message = s.title() + ": " + text; since = SystemClock.elapsedRealtime(); return; }
                if ("done".equals(phase) && s == Step.INCENSE) {
                    // The incense is going; the walk follows ("... · 490 s" left, or "... · 15 min" from older
                    // native code). Its end is fixed now, so a slow start of the walk doesn't move it.
                    int seconds = 15 * 60;
                    java.util.regex.Matcher m = java.util.regex.Pattern.compile("(\\d+) (s|min)$").matcher(text);
                    if (m.find()) seconds = Integer.parseInt(m.group(1)) * ("min".equals(m.group(2)) ? 60 : 1);
                    seconds = Math.max(1, Math.min(3600, seconds));
                    incenseSeconds = seconds; incenseUntil = SystemClock.elapsedRealtime() + seconds * 1000L; incenseWalkStarted = false;
                    message = s.title() + ": " + I18n.format("ezd_incense_walking", clock(seconds));
                    return;
                }
                if ("done".equals(phase)) finishStep(s, text, true);
                else if ("skipped".equals(phase)) finishStep(s, I18n.format("ezd_skipped_prefix", text), false);
                else finishStep(s, I18n.format("stopped".equals(phase) ? "ezd_stopped_prefix" : "ezd_error_prefix", text), false);
            }
        } catch (Exception invalid) {
            Control.event("ez-dailies-diagnostic", "Invalid controller event: " + invalid.getClass().getSimpleName() + ": " + invalid.getMessage());
        }
    }

    // Holds LOCK.
    private static void finishStep(Step s, String text, boolean done) {
        String day = today();
        if (text.isEmpty()) text = I18n.t(done ? "ezd_done" : "ezd_skipped");
        record(s, text, day);
        String lower = text.toLowerCase(Locale.ROOT);
        failed[s.ordinal()] = !done && (text.startsWith(I18n.t("ezd_status_stopped")) || text.startsWith(I18n.t("ezd_error_prefix").replace("%s", "").trim()) || lower.startsWith("batch stopped") || lower.startsWith("stopping"));
        if (done) progress.mark(AccountProfiles.currentId(), day, s.bit());
        current = -1; started = false; token++; incenseUntil = 0; incenseWalkStarted = false;
        Control.event("ez-dailies-step", s.label + ": " + results[s.ordinal()]);
    }

    /** Called by the main movement loop: hands out the next step and watches the Java-side ones. */
    public static void tick(boolean manual) {
        Step step; boolean begin;
        synchronized (LOCK) {
            if (!running) return;
            if (current < 0) {
                int next = -1;
                for (Step s : ORDER) if ((queue & s.bit()) != 0) { next = s.ordinal(); break; }
                if (next < 0) {
                    StringBuilder bad = new StringBuilder();
                    for (Step s : ORDER) {
                        if (failed[s.ordinal()])
                            bad.append(bad.length() == 0 ? "" : ", ").append(s.title());
                    }
                    running = false; statusDay = today(); message = bad.length() == 0 ? I18n.t("ezd_status_done") : I18n.format("ezd_status_done_incomplete", bad);
                    Control.saveSettings(); Control.event("ez-dailies-session", message); return;
                }
                queue &= ~(1 << next); current = next; started = false; since = SystemClock.elapsedRealtime();
                Step s = Step.values()[next];
                message = I18n.format("ezd_step_starting", s.title());
                String day = today();
                // A buddy cycle spends the game's daily buddy swaps, so a second run waits for tomorrow too.
                if (!again && (s == Step.GIFTS || s == Step.ROUTE || s == Step.LEADER || (s == Step.BUDDY && buddyCycle)) && progress.isDone(AccountProfiles.currentId(), day, s.bit())) { record(s, I18n.t("ezd_done_earlier"), day); failed[s.ordinal()] = false; current = -1; return; }
                if ((s == Step.ROUTE || s == Step.INCENSE) && !Control.desiredEnabled()) { record(s, I18n.t("ezd_skipped_needs_spoof"), day); failed[s.ordinal()] = false; current = -1; return; }
                incenseUntil = 0; incenseWalkStarted = false;
            }
            step = Step.values()[current]; begin = !started;
            if (step == Step.INCENSE && incenseUntil > 0) begin = !incenseWalkStarted;
            else if (step.nativeStep != 0) {
                started = true;
                if (SystemClock.elapsedRealtime() - since > (step == Step.LEADER ? LEADER_LIMIT_MS : NATIVE_LIMIT_MS)) finishStep(step, I18n.t("ezd_error_no_answer"), false);
                return;
            }
        }
        // Java-side steps run outside LOCK: they call into other automations' locks.
        if (step == Step.GIFTS) tickGifts(begin);
        else if (step == Step.ROUTE) tickRoute(begin);
        else if (step == Step.INCENSE) tickIncense(begin);
    }

    /** The walk after the native side started the incense: the 10.5 km/h straight line, as long as the incense. */
    private static void tickIncense(boolean begin) {
        if (begin) {
            long left;
            double chosen;
            synchronized (LOCK) { if (!current(Step.INCENSE)) return; left = incenseUntil - SystemClock.elapsedRealtime(); incenseWalkStarted = true; chosen = incenseHeading; }
            double bearing = Double.isFinite(chosen) ? chosen : Control.engine.bearing;
            double heading = Double.isFinite(bearing) ? ((Math.round(bearing) % 360) + 360) % 360 : 0;
            try { OneShotAutomation.startDailiesIncense(heading, left, autoBird); }
            catch (IllegalStateException | IllegalArgumentException refused) {
                synchronized (LOCK) { if (current(Step.INCENSE)) finishStep(Step.INCENSE, I18n.format("ezd_error_incense_walk", refused.getMessage()), false); }
            }
            return;
        }
        boolean walking = OneShotAutomation.incenseRunning();
        String status = OneShotAutomation.incenseStatus();
        synchronized (LOCK) {
            if (!current(Step.INCENSE)) return;
            if (walking) { message = Step.INCENSE.title() + ": " + status; return; }
            boolean done = status.startsWith("Session complete");
            finishStep(Step.INCENSE, status.startsWith("Session complete") ? I18n.format("ezd_walked_incense", clock(incenseSeconds)) : status, done);
        }
    }

    private static String clock(int seconds) { return seconds / 60 + ":" + String.format(Locale.US, "%02d", seconds % 60); }
    private static boolean current(Step step) { return running && current == step.ordinal(); }

    private static void tickGifts(boolean begin) {
        if (begin) {
            try { GiftBatchSettings.start(GiftBatchSettings.fullBagDefault(), GiftBatchSettings.pinPostcardsDefault()); }
            catch (IllegalStateException | IllegalArgumentException refused) {
                synchronized (LOCK) { if (current(Step.GIFTS)) finishStep(Step.GIFTS, I18n.format("ezd_skipped_prefix", refused.getMessage()), false); }
                return;
            }
            synchronized (LOCK) { if (current(Step.GIFTS)) { started = true; message = Step.GIFTS.title() + ": " + I18n.t("ezd_gifts_running"); } }
            return;
        }
        if (GiftBatchSettings.running()) return;
        String result = GiftBatchSettings.status();
        int cut = result.indexOf('\n');
        String line = cut < 0 ? result : result.substring(0, cut);
        // A pass cut off by the game (not by Stop, which ends the session first) gets one more try.
        String low = line.toLowerCase(Locale.US);
        boolean interrupted = low.startsWith("batch stopped") || low.startsWith("stopping");
        synchronized (LOCK) {
            if (!current(Step.GIFTS)) return;
            if (interrupted && !giftRetried) {
                giftRetried = true; started = false; message = Step.GIFTS.title() + ": " + I18n.t("ezd_retrying");
                Control.event("ez-dailies-step", Step.GIFTS.label + ": " + line + "; retrying");
                return;
            }
            // A stopped pass isn't done: it must not count as today's gifts, so the next run tries again.
            finishStep(Step.GIFTS, line, !low.contains("error") && !interrupted);
        }
    }

    private static void tickRoute(boolean begin) {
        long now = SystemClock.elapsedRealtime();
        if (begin) {
            Control.setGameRoutesPlanning(true);  // asks the game for the nearby Routes
            synchronized (LOCK) { if (current(Step.ROUTE)) { started = true; walkingRoute = false; since = routeBegan = now; message = Step.ROUTE.title() + ": " + I18n.t("ezd_route_looking"); } }
            return;
        }
        boolean walking = Control.gameRoutesRunning();
        String routeStatus = Control.gameRoutesStatus();
        boolean mapShown = Control.vgpMapVisible();
        boolean release = false, tryStart = false, stopRoute = false;
        synchronized (LOCK) {
            if (!current(Step.ROUTE)) return;
            long age = now - since;
            if (!walkingRoute && !walking && !mapShown && now - routeBegan <= ROUTE_MAP_WAIT_MS) {
                // Another screen (a battle still running, a dialog) covers the map. The game does not count
                // Route progress there, so the walk would reach the end without being completable.
                message = Step.ROUTE.title() + ": " + I18n.t("ezd_route_waiting_map");
                since = now;  // the Route list wait starts once the map is back
                return;
            }
            if (!walkingRoute) {
                if (walking) { walkingRoute = true; since = now; release = true; message = Step.ROUTE.title() + ": " + routeStatus; }
                else if (age > ROUTE_LIST_MS) {
                    finishStep(Step.ROUTE, I18n.format("ezd_skipped_prefix", routeStatus == null || routeStatus.isEmpty() ? I18n.t("ezd_no_route_nearby") : routeStatus), false);
                    release = true;
                } else tryStart = true;
            } else if (!walking) {
                boolean done = routeStatus != null && routeStatus.startsWith("Done: 1 ");
                finishStep(Step.ROUTE, done ? I18n.t("ezd_completed_route") : I18n.format("ezd_stopped_prefix", routeStatus), done);
            } else if (age > ROUTE_LIMIT_MS) {
                finishStep(Step.ROUTE, I18n.t("ezd_route_too_long"), false);
                release = true; stopRoute = true;
            } else message = Step.ROUTE.title() + ": " + routeStatus;
        }
        if (release) Control.setGameRoutesPlanning(false);
        if (stopRoute) Control.stopGameRoutes();
        if (tryStart) { try { Control.startGameRoutes(1); } catch (IllegalArgumentException notReady) { } }
    }
}
