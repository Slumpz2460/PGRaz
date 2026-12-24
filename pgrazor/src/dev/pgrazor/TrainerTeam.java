package dev.pgrazor;

import android.os.SystemClock;

/** One account-bound check before any gym travel. Only the main thread drives transitions. */
final class TrainerTeam {
    enum Mode {
        ASK("Ask each time"), RED("Valor"), BLUE("Mystic"), YELLOW("Instinct"), SKIP("Skip unassigned accounts");
        final String label;
        Mode(String label) { this.label = label; }
        String localized() {
            switch (this) {
                case ASK: return I18n.t("team_mode_ask");
                case RED: return I18n.t("team_mode_valor");
                case BLUE: return I18n.t("team_mode_mystic");
                case YELLOW: return I18n.t("team_mode_instinct");
                default: return I18n.t("team_mode_skip");
            }
        }
        static Mode read(String s) {
            for (Mode m : values()) if (m.name().equals(s)) return m;
            return ASK;
        }
        boolean team() { return this != ASK && this != SKIP; }
    }
    enum State { CHECK, CHOOSE, JOIN, READY, SKIP, STOP }
    private static volatile TrainerTeam current;
    private static long sequence = System.currentTimeMillis();
    final MultiAccount.Kind kind;
    final String account, trainer;
    final Mode mode;
    final Runnable single;
    final String token = Long.toString(++sequence);
    private volatile String response = "", command;
    private long since = SystemClock.elapsedRealtime();
    private Mode choice;
    State state = State.CHECK;
    String message = I18n.t("team_checking");

    static boolean required(MultiAccount.Kind kind) {
        return kind == MultiAccount.Kind.RAID || kind == MultiAccount.Kind.GYM;
    }
    static TrainerTeam begin(MultiAccount.Kind kind, Mode mode, Runnable single) {
        if (current != null) throw new IllegalStateException(I18n.t("multiacc_finish_team_check_first"));
        if (!AccountSwitcher.ready()) throw new IllegalStateException(I18n.t("team_wait_trainer"));
        return current = new TrainerTeam(kind, mode, single);
    }
    private TrainerTeam(MultiAccount.Kind kind, Mode mode, Runnable single) {
        this.kind = kind;
        this.mode = single == null ? mode : Mode.ASK;
        this.single = single;
        account = AccountSwitcher.current();
        trainer = AccountSwitcher.trainer(account);
        if (trainer.isEmpty()) throw new IllegalStateException(I18n.t("team_wait_profile"));
        command = "TM1|" + token + "|READ";
    }
    static TrainerTeam pending() { return current; }
    static void reset() {
        TrainerTeam check = current;
        if (check != null) check.release();
    }
    static String config() {
        TrainerTeam t = current;
        return t != null && t.sameAccount() && Control.automationReady() ? t.command : null;
    }
    static void publish(String detail) {
        TrainerTeam t = current;
        if (t != null && detail.startsWith(t.token + "|")) t.response = detail.substring(t.token.length()+1);
    }
    private boolean sameAccount() {
        return AccountSwitcher.ready() && account.equals(AccountSwitcher.current());
    }
    void choose(Mode team) {
        if (current != this || state != State.CHOOSE || !team.team()) return;
        if (!sameAccount() || !Control.automationReady()) { stop(I18n.t("team_trainer_changed")); return; }
        choice = team;
        state = State.JOIN;
        message = I18n.t("team_wait_confirmation");
        since = SystemClock.elapsedRealtime();
        command = "TM1|" + token + "|" + team.name();
    }
    void stop(String reason) {
        command = null;
        state = State.STOP;
        message = reason;
    }
    void release() {
        if (current != this) return;
        command = null;
        current = null;
        TrainerTeamUi.close();
    }
    void poll() {
        if (state == State.STOP) return;
        if (!sameAccount() || !Control.automationReady()) { stop(I18n.t("team_trainer_changed")); return; }
        String reply = response;
        if (reply.equals("ERROR") || reply.startsWith("ERROR|")) {
            stop(reply.equals("ERROR|team join declined") || reply.equals("ERROR|team join rejected")
                ? I18n.t("team_declined")
                : I18n.t("team_not_confirmed"));
            return;
        }
        if (state == State.CHOOSE) return; // A player's decision has no timer.
        if (SystemClock.elapsedRealtime() - since >= 30000) {
            stop(I18n.t("team_check_timeout")); return;
        }
        if (state == State.CHECK && reply.equals("UNSET")) {
            if (mode == Mode.SKIP) { state = State.SKIP; message = I18n.t("team_skipped_no_team"); return; }
            state = State.CHOOSE;
            message = I18n.t("team_choose");
            if (mode.team()) choose(mode);
            else TrainerTeamUi.ask(this);
        } else if (Mode.read(reply).team()) {
            if (state == State.JOIN && !choice.name().equals(reply)) stop(I18n.t("team_mismatch"));
            else state = State.READY;
        }
    }
    static void tickSingle() {
        TrainerTeam t = current;
        if (t == null || t.single == null) return;
        if (MultiAccount.running() || MultiAccount.otherRunning(null)) t.stop(I18n.t("team_another_automation"));
        t.poll();
        if (t.state != State.READY && t.state != State.STOP) return;
        t.release();
        if (t.state == State.STOP) { TrainerTeamUi.notice(t.message); return; }
        try { t.single.run(); }
        catch (IllegalArgumentException | IllegalStateException e) { TrainerTeamUi.notice(e.getMessage()); }
    }
}
