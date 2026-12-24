package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.text.InputType;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.Toast;
import java.util.Locale;

/**
 * Quick-teleport modals for the {@link QuickMenu}. Both delegate the actual move to a
 * {@link TeleportTarget} (the host validates readiness and calls {@link Control#teleport}, or
 * {@link Control#walkTo} for the coordinate modal's Walk button),
 * and reuse the shared {@link SavedPlaces} store. Persistence reads run off the UI thread.
 */
public final class QuickLocationDialogs {
    private QuickLocationDialogs() {}

    /** Applies a destination; returns false when it was rejected so the modal can stay open. */
    public interface TeleportTarget { boolean teleport(double latitude, double longitude); }

    /** A simple latitude/longitude modal (no speed field): Teleport there, or Walk there at the current speed. */
    public static void showTeleport(Activity activity, TeleportTarget target, TeleportTarget walk) {
        // QuickMenu invokes this right after its popup dismisses; Activity window focus can still
        // be transitioning at that point, so focus is not a reliable signal that the tap was lost.
        if (activity.isFinishing() || activity.isDestroyed()) return;
        Context ctx = themed(activity);
        LinearLayout form = new LinearLayout(ctx); form.setOrientation(LinearLayout.VERTICAL);
        int p = dp(ctx, 22); form.setPadding(p, dp(ctx, 8), p, dp(ctx, 8));
        // Where you are now, with a button to copy it.
        final double hereLat = Control.engine.latitude, hereLon = Control.engine.longitude;
        LinearLayout here = new LinearLayout(ctx); here.setGravity(android.view.Gravity.CENTER_VERTICAL);
        android.widget.TextView hereText = new android.widget.TextView(ctx);
        hereText.setText(I18n.format("quickloc_here", CoordinateClipboard.text(hereLat, hereLon))); hereText.setTextSize(14);
        here.addView(hereText, new LinearLayout.LayoutParams(0, -2, 1));
        android.widget.Button copy = new android.widget.Button(ctx); copy.setText(I18n.t("quickloc_copy")); copy.setAllCaps(false); copy.setTextSize(13);
        copy.setContentDescription(I18n.t("quickloc_copy_desc"));
        Theme.setButtonBackground(copy);
        copy.setOnClickListener(v -> CoordinateClipboard.copy(activity, hereLat, hereLon, I18n.t("worldmap_copied_my")));
        here.addView(copy, new LinearLayout.LayoutParams(dp(ctx, 76), dp(ctx, 48)));
        android.widget.Button favorite = new android.widget.Button(ctx); favorite.setText(I18n.t("quickloc_favorite")); favorite.setAllCaps(false); favorite.setTextSize(13);
        favorite.setContentDescription(I18n.t("quickloc_favorite_desc"));
        Theme.setButtonBackground(favorite);
        favorite.setOnClickListener(v -> saveFavorite(activity, hereLat, hereLon));
        LinearLayout.LayoutParams favoriteLp = new LinearLayout.LayoutParams(dp(ctx, 92), dp(ctx, 48)); favoriteLp.leftMargin = dp(ctx, 6);
        here.addView(favorite, favoriteLp);
        LinearLayout.LayoutParams hereLp = new LinearLayout.LayoutParams(-1, -2); hereLp.bottomMargin = dp(ctx, 8);
        form.addView(here, hereLp);
        EditText coordinates = input(ctx, I18n.t("quickloc_coords_hint"));
        coordinates.setText(CoordinateClipboard.coordinates(activity));
        coordinates.setSelectAllOnFocus(true);
        form.addView(coordinates);
        AlertDialog dialog = Theme.builder(ctx).setTitle(I18n.t("quickloc_go_title")).setView(form)
            .setNegativeButton(I18n.t("cancel"), null).setNeutralButton(I18n.t("map_tap_walk"), null).setPositiveButton(I18n.t("worldmap_teleport"), null).create();
        dialog.setOnShowListener(d -> {
            Theme.style(form); Theme.chrome(dialog);
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
                double[] point;
                try { point=CoordinateInput.parse(coordinates.getText().toString()); }
                catch (IllegalArgumentException e) { coordinates.setError(e.getMessage()); return; }
                TeleportDialog.confirm(activity,point[0],point[1],(lat,lon)->{
                    if(!target.teleport(lat,lon))return false;
                    dialog.dismiss();return true;
                });
            });
            // Walking needs no cooldown check: it starts from where you are at the current speed.
            dialog.getButton(AlertDialog.BUTTON_NEUTRAL).setOnClickListener(v -> {
                double[] point;
                try { point=CoordinateInput.parse(coordinates.getText().toString()); }
                catch (IllegalArgumentException e) { coordinates.setError(e.getMessage()); return; }
                if(walk.teleport(point[0],point[1])){
                    dialog.dismiss();
                    Toast.makeText(activity,I18n.format("quickloc_walking_to",CoordinateClipboard.text(point[0],point[1])),Toast.LENGTH_SHORT).show();
                }
            });
        });
        show(activity,dialog);
    }

    /** Lists favorites; tapping one offers Teleport, Walk here, Rename and Delete. */
    public static void showFavorites(Activity activity, TeleportTarget target, TeleportTarget walk) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        listFavorites(activity, target, walk);
    }
    // Reopened after Rename / Delete / Cancel, when the closing dialog may still hold window focus.
    static void listFavorites(Activity activity, TeleportTarget target, TeleportTarget walk) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        new Thread(() -> {
            SavedPlaces.Snapshot snapshot;
            try { snapshot = new SavedPlaces(activity).read(); } catch (RuntimeException e) { snapshot = null; }
            final SavedPlaces.Snapshot snap = snapshot;
            activity.runOnUiThread(() -> {
                if (activity.isFinishing() || activity.isDestroyed()) return;
                AlertDialog.Builder b = Theme.builder(themed(activity)).setTitle(I18n.t("worldmap_favorites")).setNegativeButton(I18n.t("close"), null)
                    .setNeutralButton(I18n.t("quickloc_import"), (d, w) -> importFavorites(activity, () -> listFavorites(activity, target, walk)));
                if (snap == null) { b.setMessage(I18n.t("quickloc_fav_unreadable")); show(activity,b.create()); return; }
                if (snap.entries.isEmpty()) {
                    b.setMessage(snap.damaged ? I18n.t("quickloc_fav_unreadable") : I18n.t("quickloc_fav_empty"));
                    show(activity,b.create()); return;
                }
                show(activity,ChoiceList.attach(b.create(),favoriteLabels(activity,snap),
                    which -> favoriteActions(activity,snap.entries.get(which),target,walk,null,() -> listFavorites(activity,target,walk))));
                if (snap.damaged) Toast.makeText(activity, I18n.t("worldmap_favorites_some_damaged"), Toast.LENGTH_LONG).show();
            });
        }, "pgrazor-favorites-read").start();
    }

    /** The list rows shared by the quick menu and the World map: name, coordinates, then local date and time. */
    static String[] favoriteLabels(Context context, SavedPlaces.Snapshot snap) {
        long now = System.currentTimeMillis();
        boolean hours24 = android.text.format.DateFormat.is24HourFormat(context);
        String[] names = new String[snap.entries.size()];
        for (int i = 0; i < names.length; i++) {
            SavedPlaces.Entry e = snap.entries.get(i);
            String local = LocalTimeClock.dateTime(e.latitude, e.longitude, now, hours24);
            names[i] = String.format(Locale.US, "%s\n%s%.6f, %.6f", e.name, e.folder.isEmpty() ? "" : e.folder + " · ", e.latitude, e.longitude)
                + (local == null ? "" : "\n" + local);
        }
        return names;
    }

    /**
     * Options for one favorite, the same in the quick menu and on the World map: Show on map (map only,
     * when showOnMap is given), Teleport (through the cooldown confirmation), Walk here (when walk is
     * given), Rename and Delete. Cancel, Rename and Delete go back to the list through reopen.
     */
    static void favoriteActions(Activity activity, SavedPlaces.Entry entry, TeleportTarget teleport, TeleportTarget walk,
                                java.util.function.Consumer<SavedPlaces.Entry> showOnMap, Runnable reopen) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        java.util.List<String> labels = new java.util.ArrayList<>();
        java.util.List<Runnable> actions = new java.util.ArrayList<>();
        if (showOnMap != null) { labels.add(I18n.t("quickloc_show_on_map")); actions.add(() -> showOnMap.accept(entry)); }
        labels.add(I18n.format("quickloc_teleport_dest", TeleportDialog.duration(Cooldown.remainingAt(entry.latitude, entry.longitude))));
        actions.add(() -> TeleportDialog.confirm(activity, entry.latitude, entry.longitude, teleport::teleport));
        if (walk != null) {
            labels.add(I18n.t("quickloc_walk_entry"));
            actions.add(() -> {
                if (walk.teleport(entry.latitude, entry.longitude))
                    Toast.makeText(activity, I18n.format("quickloc_walking_to", entry.name), Toast.LENGTH_SHORT).show();
            });
        }
        labels.add(I18n.t("quickloc_rename_entry")); actions.add(() -> renamePlace(activity, entry, reopen));
        labels.add(I18n.t("quickloc_delete_entry")); actions.add(() -> deletePlace(activity, entry, reopen));
        AlertDialog dialog = Theme.builder(themed(activity)).setTitle(entry.name)
            .setNegativeButton(I18n.t("cancel"), (d, w) -> reopen.run()).create();
        show(activity, ChoiceList.attach(dialog, labels.toArray(new String[0]), which -> actions.get(which).run()));
    }

    private static void renamePlace(Activity activity, SavedPlaces.Entry entry, Runnable reopen) {
        Context ctx = themed(activity);
        EditText name = input(ctx, I18n.format("quickloc_place_name_hint", SavedPlaces.NAME_LIMIT));
        name.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        name.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(SavedPlaces.NAME_LIMIT)});
        name.setText(entry.name); name.setSelection(name.getText().length());
        LinearLayout form = new LinearLayout(ctx); form.setOrientation(LinearLayout.VERTICAL);
        int p = dp(ctx, 22); form.setPadding(p, dp(ctx, 8), p, dp(ctx, 8)); form.addView(name);
        AlertDialog dialog = Theme.builder(ctx).setTitle(I18n.t("quickloc_rename_title")).setView(form)
            .setNegativeButton(I18n.t("cancel"), (d, w) -> reopen.run()).setPositiveButton(I18n.t("save"), null).create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            final String value = name.getText().toString();
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
            new Thread(() -> {
                String error = null;
                try { if (!new SavedPlaces(activity).rename(entry.id, value)) error = I18n.t("quickloc_place_missing"); }
                catch (java.io.IOException | RuntimeException e) { error = e.getMessage() == null ? I18n.t("quickloc_rename_failed") : e.getMessage(); }
                final String failed = error;
                activity.runOnUiThread(() -> {
                    if (!dialog.isShowing()) return;
                    if (failed != null) { dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true); name.setError(failed); return; }
                    dialog.dismiss(); reopen.run();
                });
            }, "pgrazor-favorites-rename").start();
        }));
        show(activity, dialog);
    }

    private static void deletePlace(Activity activity, SavedPlaces.Entry entry, Runnable reopen) {
        AlertDialog confirm = Theme.builder(themed(activity)).setTitle(I18n.t("quickloc_delete_title"))
            .setMessage(I18n.format("quickloc_delete_message", entry.name))
            .setNegativeButton(I18n.t("cancel"), (d, w) -> reopen.run()).setPositiveButton(I18n.t("delete"), null).create();
        confirm.setOnShowListener(d -> confirm.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            confirm.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
            new Thread(() -> {
                boolean ok;
                try { new SavedPlaces(activity).remove(entry.id); ok = true; } catch (java.io.IOException | RuntimeException e) { ok = false; }
                final boolean deleted = ok;
                activity.runOnUiThread(() -> {
                    if (!confirm.isShowing()) return;
                    if (!deleted) { confirm.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true); Toast.makeText(activity, I18n.t("quickloc_delete_failed"), Toast.LENGTH_LONG).show(); return; }
                    confirm.dismiss();
                    Toast.makeText(activity, I18n.format("quickloc_deleted", entry.name), Toast.LENGTH_SHORT).show();
                    reopen.run();
                });
            }, "pgrazor-favorites-delete").start();
        }));
        show(activity, confirm);
    }

    /**
     * Picks a file and adds its places to Favorites (CSV/TSV, GPX waypoints, KML placemarks or
     * "lat, lng" lines; see {@link FavoritesImport}). The picker closes open dialogs, so reopen runs
     * after the import or a cancelled pick.
     */
    static void importFavorites(Activity activity, Runnable reopen) {
        GpxDocuments.open(activity, new GpxDocuments.Callback() {
            @Override public void onPicked(android.net.Uri uri) {
                new Thread(() -> {
                    String message;
                    try {
                        FavoritesImport.Result parsed = FavoritesImport.parse(readText(activity, uri));
                        java.util.List<SavedPlaces.Entry> entries = new java.util.ArrayList<>();
                        int bad = parsed.skipped;
                        for (FavoritesImport.Row r : parsed.rows) {
                            try { entries.add(new SavedPlaces.Entry(r.name, r.latitude, r.longitude, r.folder)); }
                            catch (IllegalArgumentException e) { bad++; }
                        }
                        if (entries.isEmpty()) message = I18n.t("quickloc_no_places");
                        else {
                            SavedPlaces.Added a = new SavedPlaces(activity).addAll(entries);
                            StringBuilder m = new StringBuilder(I18n.format(a.added == 1 ? "quickloc_added_one" : "quickloc_added_many", a.added));
                            java.util.List<String> skips = new java.util.ArrayList<>();
                            if (a.duplicates > 0) skips.add(I18n.format("quickloc_skip_already", a.duplicates));
                            if (a.full > 0) skips.add(I18n.format("quickloc_skip_full", a.full, SavedPlaces.LIMIT));
                            if (bad > 0) skips.add(I18n.format("quickloc_skip_unreadable", bad));
                            if (!skips.isEmpty()) m.append(I18n.format("quickloc_skip_suffix", android.text.TextUtils.join(", ", skips)));
                            message = m.append('.').toString();
                        }
                    } catch (java.io.IOException | RuntimeException e) {
                        message = e.getMessage() == null ? I18n.t("quickloc_read_failed") : e.getMessage();
                    }
                    final String done = message;
                    activity.runOnUiThread(() -> {
                        if (activity.isFinishing() || activity.isDestroyed()) return;
                        Toast.makeText(activity, done, Toast.LENGTH_LONG).show();
                        reopen.run();
                    });
                }, "pgrazor-favorites-import").start();
            }
            @Override public void onCancelled() { if (!activity.isFinishing() && !activity.isDestroyed()) reopen.run(); }
        });
    }

    private static String readText(Activity activity, android.net.Uri uri) throws java.io.IOException {
        final int limit = 1024 * 1024;
        try (java.io.InputStream in = activity.getContentResolver().openInputStream(uri)) {
            if (in == null) throw new java.io.IOException(I18n.t("quickloc_open_failed"));
            java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
            byte[] buf = new byte[8192];
            for (int n; (n = in.read(buf)) > 0; ) {
                if (out.size() + n > limit) throw new java.io.IOException(I18n.t("quickloc_file_too_large"));
                out.write(buf, 0, n);
            }
            return new String(out.toByteArray(), java.nio.charset.StandardCharsets.UTF_8);
        }
    }

    private static void show(Activity activity,AlertDialog dialog){
        DialogLifecycle.bind(activity,dialog,null);
        Theme.applyPanelMinimumWidth(dialog);
        dialog.show();
        // The quick menu's panel look (centred title, rule, rounded card, pill buttons) for every dialog
        // here: Favorites, its actions, Rename, Delete and Save. Applied after show() so each dialog's own
        // show listener (button handlers) stays in place; styling twice is harmless.
        Theme.chrome(dialog);
    }

    /** Names and saves a location as a favorite (the World map's Favorites). */
    private static void saveFavorite(Activity activity, double latitude, double longitude) {
        if (activity.isFinishing() || activity.isDestroyed()) return;
        Context ctx = themed(activity);
        LinearLayout form = new LinearLayout(ctx); form.setOrientation(LinearLayout.VERTICAL);
        int p = dp(ctx, 22); form.setPadding(p, dp(ctx, 8), p, dp(ctx, 8));
        android.widget.TextView where = new android.widget.TextView(ctx); where.setText(CoordinateClipboard.text(latitude, longitude)); where.setTextSize(14);
        form.addView(where);
        EditText name = input(ctx, I18n.format("quickloc_place_name_hint", SavedPlaces.NAME_LIMIT));
        name.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_CAP_SENTENCES);
        name.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(SavedPlaces.NAME_LIMIT)});
        form.addView(name);
        AlertDialog dialog = Theme.builder(ctx).setTitle(I18n.t("worldmap_favorites_add_title")).setView(form)
            .setNegativeButton(I18n.t("cancel"), null).setPositiveButton(I18n.t("save"), null).create();
        dialog.setOnShowListener(d -> dialog.getButton(AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            final SavedPlaces.Entry entry;
            try { entry = new SavedPlaces.Entry(name.getText().toString(), latitude, longitude); }
            catch (IllegalArgumentException e) { name.setError(e.getMessage()); return; }
            dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(false);
            new Thread(() -> {
                String error = null;
                try { new SavedPlaces(activity).add(entry); }
                catch (java.io.IOException | RuntimeException e) { error = e.getMessage() == null ? I18n.t("quickloc_save_failed") : e.getMessage(); }
                final String failed = error;
                activity.runOnUiThread(() -> {
                    if (!dialog.isShowing()) return;
                    if (failed != null) { dialog.getButton(AlertDialog.BUTTON_POSITIVE).setEnabled(true); name.setError(failed); return; }
                    dialog.dismiss();
                    Toast.makeText(activity, I18n.format("quickloc_saved", entry.name), Toast.LENGTH_SHORT).show();
                });
            }, "pgrazor-favorites-save").start();
        }));
        show(activity, dialog);
    }

    private static EditText input(Context ctx, String hint) {
        EditText e = new EditText(ctx); e.setSingleLine(true); e.setHint(hint);
        e.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        return e;
    }
    private static Context themed(Activity a) {
        return Theme.wrap(a);
    }
    private static int dp(Context c, float x) { return Math.round(x * c.getResources().getDisplayMetrics().density); }
}
