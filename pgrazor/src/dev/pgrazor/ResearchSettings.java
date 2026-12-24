package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.ColorDrawable;
import android.os.Handler;
import android.os.Looper;
import android.text.Editable;
import android.text.TextWatcher;
import android.widget.CheckBox;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;
import java.util.List;
import java.util.Properties;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * Research automation: auto-claim completed field, Special and Timed research, auto-remove selected
 * field research tasks, and complete some tasks for the player.
 * Preferences persist with Control's other settings; the native coordinator reads {@link #config()}
 * on its transport loop and reports the observed task catalog and request results to
 * {@link #publish(String)}.
 */
public final class ResearchSettings {
    private ResearchSettings() {}
    private static final ResearchPreferences preferences = new ResearchPreferences();
    private static final Object LOCK = new Object();
    private static String message = "";
    private static int claimed, removed, caught, snapshots;
    // Categories the player opened in the Research dialog (UI thread only); closed until opened, and
    // remembered until the game restarts.
    private static final java.util.Set<String> expanded = new java.util.HashSet<>();

    public static void read(Properties p) { preferences.read(p); }
    public static void write(Properties p) { preferences.write(p); }
    public static String config() { return preferences.config(); }
    static boolean automating() { return preferences.automating(); }

    /** Native "research" events: the observed catalog, or one request result. */
    public static void publish(String detail) {
        try {
            JSONObject o = new JSONObject(detail);
            String phase = o.optString("phase", "");
            if ("story".equals(phase) || "needs".equals(phase) || phase.endsWith("-wait")) return;  // the story research listing is for the log
            if ("catalog".equals(phase)) {
                JSONArray tasks = o.optJSONArray("tasks");
                boolean changed = false;
                for (int i = 0; tasks != null && i < tasks.length(); i++) {
                    JSONObject t = tasks.optJSONObject(i);
                    if (t != null) changed |= preferences.observe(t.optString("t"), t.optString("d"), t.optString("r"), t.optString("c"));
                }
                if (changed) Control.saveSettings();
                return;
            }
            synchronized (LOCK) {
                if ("claimed".equals(phase)) claimed++;
                if ("removed".equals(phase)) removed++;
                if ("caught".equals(phase)) caught++;
                if ("snapshot".equals(phase)) snapshots++;
                message = o.optString("message", "");
            }
        } catch (Exception ignored) {}
    }

    static String status() {
        synchronized (LOCK) {
            String counts = snapshots > 0
                ? I18n.format("research_session_snapshots", claimed, removed, caught, snapshots)
                : I18n.format("research_session_counts", claimed, removed, caught);
            return message.isEmpty() ? counts : I18n.format("research_last", counts, message);
        }
    }

    public static void show(Activity activity) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed()) return;
        Context ui = Theme.wrap(activity);
        LinearLayout body = new LinearLayout(ui); body.setOrientation(LinearLayout.VERTICAL);
        int pad = Theme.dp(ui, 16); body.setPadding(pad, pad, pad, pad);

        CheckBox claim = new CheckBox(ui); claim.setText(I18n.t("research_claim_field"));
        claim.setChecked(preferences.claim()); body.addView(claim);
        TextView claimHelp = new TextView(ui);
        claimHelp.setText(I18n.t("research_claim_help"));
        body.addView(claimHelp);

        CheckBox claimSpecial = new CheckBox(ui); claimSpecial.setText(I18n.t("research_claim_special"));
        claimSpecial.setChecked(preferences.claimSpecial()); body.addView(claimSpecial);
        CheckBox claimTimed = new CheckBox(ui); claimTimed.setText(I18n.t("research_claim_timed"));
        claimTimed.setChecked(preferences.claimTimed()); body.addView(claimTimed);
        CheckBox claimOther = new CheckBox(ui); claimOther.setText(I18n.t("research_claim_other"));
        claimOther.setChecked(preferences.claimOther()); body.addView(claimOther);
        TextView storyHelp = new TextView(ui);
        storyHelp.setText(I18n.t("research_story_help"));
        body.addView(storyHelp);

        CheckBox doTasks = new CheckBox(ui); doTasks.setText(I18n.t("research_tasks_auto"));
        doTasks.setChecked(preferences.tasks()); body.addView(doTasks);
        LinearLayout kinds = new LinearLayout(ui); kinds.setOrientation(LinearLayout.VERTICAL); kinds.setPadding(pad, 0, 0, 0);
        CheckBox taskSnapshot = new CheckBox(ui); taskSnapshot.setText(I18n.t("research_task_snapshot"));
        taskSnapshot.setChecked(preferences.taskSnapshot()); kinds.addView(taskSnapshot);
        CheckBox taskThrow = new CheckBox(ui); taskThrow.setText(I18n.t("research_task_throw"));
        taskThrow.setChecked(preferences.taskThrow()); kinds.addView(taskThrow);
        CheckBox taskBerry = new CheckBox(ui); taskBerry.setText(I18n.t("research_task_berry"));
        taskBerry.setChecked(preferences.taskBerry()); kinds.addView(taskBerry);
        CheckBox taskEvolve = new CheckBox(ui); taskEvolve.setText(I18n.t("research_evolve_catch"));
        taskEvolve.setChecked(preferences.taskEvolve()); kinds.addView(taskEvolve);
        TextView evolveHelp = new TextView(ui);
        evolveHelp.setText(I18n.t("research_evolve_help"));
        kinds.addView(evolveHelp);
        body.addView(kinds);
        Runnable kindsState = () -> { taskSnapshot.setEnabled(preferences.tasks()); taskThrow.setEnabled(preferences.tasks()); taskBerry.setEnabled(preferences.tasks()); taskEvolve.setEnabled(preferences.tasks()); kinds.setAlpha(preferences.tasks() ? 1f : 0.4f); };
        kindsState.run();
        claimSpecial.setOnCheckedChangeListener((v, on) -> { preferences.setClaimSpecial(on); Control.saveSettings(); });
        claimTimed.setOnCheckedChangeListener((v, on) -> { preferences.setClaimTimed(on); Control.saveSettings(); });
        claimOther.setOnCheckedChangeListener((v, on) -> { preferences.setClaimOther(on); Control.saveSettings(); });
        doTasks.setOnCheckedChangeListener((v, on) -> { preferences.setTasks(on); Control.saveSettings(); kindsState.run(); });
        taskSnapshot.setOnCheckedChangeListener((v, on) -> { preferences.setTaskSnapshot(on); Control.saveSettings(); });
        taskThrow.setOnCheckedChangeListener((v, on) -> { preferences.setTaskThrow(on); Control.saveSettings(); });
        taskEvolve.setOnCheckedChangeListener((v, on) -> { preferences.setTaskEvolve(on); Control.saveSettings(); });
        taskBerry.setOnCheckedChangeListener((v, on) -> { preferences.setTaskBerry(on); Control.saveSettings(); });

        CheckBox remove = new CheckBox(ui); remove.setText(I18n.t("research_remove"));
        remove.setChecked(preferences.remove()); body.addView(remove);
        TextView removeHelp = new TextView(ui);
        removeHelp.setText(I18n.t("research_remove_help"));
        body.addView(removeHelp);

        CheckBox catchEncounters = new CheckBox(ui); catchEncounters.setText(I18n.t("research_catch_encounters"));
        catchEncounters.setChecked(preferences.catchEncounters()); body.addView(catchEncounters);
        TextView catchHelp = new TextView(ui);
        catchHelp.setText(I18n.t("research_catch_help"));
        body.addView(catchHelp);

        EditText search = new EditText(ui); search.setHint(I18n.t("research_search_hint")); search.setSingleLine(true);
        body.addView(search);
        TextView empty = new TextView(ui);
        empty.setText(I18n.t("research_empty"));
        body.addView(empty);
        LinearLayout list = new LinearLayout(ui); list.setOrientation(LinearLayout.VERTICAL); body.addView(list);
        TextView status = new TextView(ui); status.setText(status()); body.addView(status);

        Runnable[] fill = new Runnable[1];
        Runnable refill = () -> list.post(fill[0]);
        fill[0] = () -> {
            list.removeAllViews();
            String query = search.getText().toString().trim();
            List<String[]> tasks = preferences.tasks(query);
            empty.setVisibility(tasks.isEmpty() && query.isEmpty() ? android.view.View.VISIBLE : android.view.View.GONE);
            // Different tasks can share their text and reward (an event and a season "Win a raid");
            // the game's task ID tells those rows apart.
            java.util.Map<String, Integer> same = new java.util.HashMap<>();
            for (String[] task : tasks) same.merge(task[1] + "\n" + task[2], 1, Integer::sum);
            for (String category : ResearchPreferences.CATEGORIES) {
                List<String> templates = new java.util.ArrayList<>();
                int picked = 0;
                for (String[] task : tasks) if (task[3].equals(category)) {
                    templates.add(task[0]);
                    if (preferences.selected(task[0])) picked++;
                }
                if (templates.isEmpty()) continue;
                // A search opens every category with a match; otherwise the player's choice holds.
                boolean open = !query.isEmpty() || expanded.contains(category);
                list.addView(categoryHeader(ui, activity, category, templates, picked, open, query.isEmpty(), refill));
                if (open) for (String[] task : tasks) if (task[3].equals(category)) list.addView(taskRow(ui, activity, task, same, refill));
            }
            Theme.style(list);
        };
        claim.setOnCheckedChangeListener((v, on) -> { preferences.setClaim(on); Control.saveSettings(); });
        remove.setOnCheckedChangeListener((v, on) -> { preferences.setRemove(on); Control.saveSettings(); });
        catchEncounters.setOnCheckedChangeListener((v, on) -> { preferences.setCatchEncounters(on); Control.saveSettings(); });
        search.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int a, int b, int c) {}
            public void onTextChanged(CharSequence s, int a, int b, int c) {}
            public void afterTextChanged(Editable s) { fill[0].run(); }
        });
        fill[0].run();

        ScrollView scroll = new ScrollView(ui); scroll.addView(body);
        AlertDialog dialog = Theme.builder(ui).setTitle(I18n.t("task_research")).setView(scroll)
            .setPositiveButton(I18n.t("autodlg_done"), null).create();
        Handler handler = new Handler(Looper.getMainLooper());
        Runnable refresh = new Runnable() {
            public void run() { if (dialog.isShowing()) { status.setText(status()); handler.postDelayed(this, 1000); } }
        };
        DialogLifecycle.bind(activity, dialog, () -> handler.removeCallbacks(refresh));
        dialog.setOnShowListener(d -> {
            Theme.applyPanelMinimumWidth(dialog);
            Theme.style(body); Theme.chrome(dialog);
            Theme.card(dialog);
            handler.post(refresh);
        });
        dialog.show();
    }

    private static String categoryName(String category) {
        if (ResearchPreferences.ENCOUNTER.equals(category)) return I18n.t("research_cat_encounter");
        if (ResearchPreferences.EVENT.equals(category)) return I18n.t("research_cat_event");
        return I18n.t("research_cat_item");
    }

    /**
     * A category's header: tapping its name opens or closes it, and its All box ticks or clears every
     * task it lists (only the search matches while a search is typed).
     */
    private static LinearLayout categoryHeader(Context ui, Activity activity, String category, List<String> templates,
                                               int picked, boolean open, boolean collapsible, Runnable refill) {
        LinearLayout row = new LinearLayout(ui);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(android.view.Gravity.CENTER_VERTICAL);
        row.setPadding(0, Theme.dp(ui, 12), 0, Theme.dp(ui, 4));
        TextView title = new TextView(ui);
        String text = (collapsible ? (open ? "▾ " : "▸ ") : "") + I18n.format("research_cat_header", categoryName(category), templates.size());
        if (picked > 0) text += I18n.format("research_ticked", picked);
        title.setText(text);
        title.setTypeface(title.getTypeface(), android.graphics.Typeface.BOLD);
        title.setPadding(0, Theme.dp(ui, 8), 0, Theme.dp(ui, 8));
        if (collapsible) title.setOnClickListener(v -> {
            if (!expanded.remove(category)) expanded.add(category);
            refill.run();
        });
        row.addView(title, new LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f));
        CheckBox all = new CheckBox(ui);
        all.setText(I18n.t("autodlg_all"));
        all.setChecked(picked == templates.size());
        all.setOnCheckedChangeListener((v, on) -> {
            try { preferences.selectAll(templates, on); Control.saveSettings(); }
            catch (IllegalArgumentException refused) { toast(activity, refused.getMessage()); }
            refill.run();
        });
        row.addView(all);
        return row;
    }

    private static CheckBox taskRow(Context ui, Activity activity, String[] task, java.util.Map<String, Integer> same,
                                    Runnable refill) {
        CheckBox box = new CheckBox(ui);
        String label = task[2].isEmpty() ? task[1] : task[1] + "\n" + task[2];
        if (same.get(task[1] + "\n" + task[2]) > 1) label += "\n" + task[0];
        box.setText(label);
        box.setChecked(preferences.selected(task[0]));
        box.setOnCheckedChangeListener((v, on) -> {
            try { preferences.select(task[0], on); Control.saveSettings(); }
            catch (IllegalArgumentException refused) { toast(activity, refused.getMessage()); }
            refill.run();
        });
        return box;
    }

    private static void toast(Activity activity, String text) {
        Toast.makeText(activity, text == null || text.isEmpty() ? I18n.t("research_not_saved") : text, Toast.LENGTH_SHORT).show();
    }
}
