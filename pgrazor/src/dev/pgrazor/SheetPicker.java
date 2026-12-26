package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.graphics.drawable.GradientDrawable;
import android.text.Editable;
import android.text.SpannableStringBuilder;
import android.text.Spanned;
import android.text.TextWatcher;
import android.text.style.AbsoluteSizeSpan;
import android.text.style.ForegroundColorSpan;
import android.util.DisplayMetrics;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.View;
import android.view.ViewGroup;
import android.view.Window;
import android.view.WindowManager;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.function.IntConsumer;

/**
 * Dark, searchable bottom-sheet picker shared by GBL league/party/day pickers and route lists.
 * One row is active at a time and gets a single accent check mark. The sheet is one surface with a
 * 1dp outline and dims the window behind it; it does not stack translucent drawers.
 */
final class SheetPicker {
    private SheetPicker() {}

    static AlertDialog show(Activity activity, String title, String[] items, int selected, IntConsumer pick) {
        if (activity == null || activity.isFinishing() || activity.isDestroyed() || items == null) return null;
        final Context ui = Theme.wrap(activity);
        final LinearLayout sheet = new LinearLayout(ui);
        sheet.setOrientation(LinearLayout.VERTICAL);
        int side = Theme.dp(ui, 16);
        sheet.setPadding(side, Theme.dp(ui, 8), side, Theme.dp(ui, 14));
        sheet.setClipToPadding(false);

        View handle = new View(ui);
        GradientDrawable handleShape = new GradientDrawable();
        handleShape.setColor(Theme.border());
        handleShape.setCornerRadius(Theme.dp(ui, 2));
        handle.setBackground(handleShape);
        LinearLayout.LayoutParams handleParams = new LinearLayout.LayoutParams(Theme.dp(ui, 36), Theme.dp(ui, 4));
        handleParams.gravity = Gravity.CENTER_HORIZONTAL;
        handleParams.bottomMargin = Theme.dp(ui, 10);
        sheet.addView(handle, handleParams);

        LinearLayout header = new LinearLayout(ui);
        header.setOrientation(LinearLayout.HORIZONTAL);
        header.setGravity(Gravity.CENTER_VERTICAL);
        TextView heading = SettingsUi.text(ui, title == null ? "" : title, (int) Theme.TYPE_SECTION, Theme.ink());
        heading.setTypeface(Theme.medium());
        heading.setMaxLines(2);
        header.addView(heading, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        TextView close = SettingsUi.text(ui, "×", (int) Theme.TYPE_TITLE, Theme.muted());
        close.setGravity(Gravity.CENTER);
        close.setContentDescription("Close picker");
        close.setBackground(SettingsUi.pressable(ui));
        close.setClickable(true);
        close.setFocusable(true);
        header.addView(close, new LinearLayout.LayoutParams(Theme.dp(ui, 44), Theme.dp(ui, 44)));
        sheet.addView(header, new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));

        final AlertDialog[] holder = new AlertDialog[1];
        if (Theme.tabsReturnHandler != null) {
            android.widget.Button tabsButton = new android.widget.Button(ui);
            tabsButton.setText(I18n.t("qm_return_to_tabs"));
            tabsButton.setAllCaps(false); tabsButton.setTypeface(Theme.medium()); tabsButton.setTextSize(14);
            tabsButton.setTextColor(Theme.accent()); tabsButton.setBackground(Theme.secondaryPill(ui)); tabsButton.setStateListAnimator(null);
            tabsButton.setContentDescription(I18n.t("qm_return_to_tabs"));
            LinearLayout.LayoutParams tabsParams = new LinearLayout.LayoutParams(-1, Theme.dp(ui, 44));
            tabsParams.topMargin = Theme.dp(ui, 2); tabsParams.bottomMargin = Theme.dp(ui, 8);
            tabsButton.setOnClickListener(v -> {
                if (holder[0] != null && holder[0].isShowing()) holder[0].dismiss();
                Theme.runTabsReturn();
            });
            sheet.addView(tabsButton, tabsParams);
        }

        EditText search = new EditText(ui);
        search.setSingleLine(true);
        search.setHint("Search");
        search.setTextSize(TypedValue.COMPLEX_UNIT_SP, Theme.TYPE_BODY);
        search.setTextColor(Theme.ink());
        search.setHintTextColor(Theme.faint());
        search.setBackground(SettingsUi.fieldBackground(ui));
        search.setPadding(Theme.dp(ui, 12), Theme.dp(ui, 8), Theme.dp(ui, 12), Theme.dp(ui, 8));
        LinearLayout.LayoutParams searchParams = new LinearLayout.LayoutParams(-1, Theme.dp(ui, 44));
        searchParams.topMargin = Theme.dp(ui, 6);
        searchParams.bottomMargin = Theme.dp(ui, 8);
        sheet.addView(search, searchParams);

        final LinearLayout rows = new LinearLayout(ui);
        rows.setOrientation(LinearLayout.VERTICAL);
        final MaxHeightScrollView scroll = new MaxHeightScrollView(ui,
            Math.round(activity.getResources().getDisplayMetrics().heightPixels * 0.58f));
        scroll.setFillViewport(false);
        scroll.setVerticalScrollBarEnabled(false);
        scroll.addView(rows, new ScrollView.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
        sheet.addView(scroll, new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));

        final Runnable[] render = new Runnable[1];
        render[0] = () -> {
            rows.removeAllViews();
            String query = search.getText().toString().trim().toLowerCase(Locale.ROOT);
            List<Integer> visible = new ArrayList<>();
            for (int i = 0; i < items.length; i++) {
                String value = items[i] == null ? "" : items[i];
                if (query.isEmpty() || value.toLowerCase(Locale.ROOT).contains(query)) visible.add(i);
            }
            if (visible.isEmpty()) {
                TextView empty = SettingsUi.text(ui, "No matches", (int) Theme.TYPE_META, Theme.muted());
                empty.setGravity(Gravity.CENTER_VERTICAL | Gravity.START);
                empty.setPadding(Theme.dp(ui, 4), Theme.dp(ui, 16), Theme.dp(ui, 4), Theme.dp(ui, 16));
                rows.addView(empty, new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
                return;
            }
            for (int position = 0; position < visible.size(); position++) {
                final int index = visible.get(position);
                LinearLayout row = new LinearLayout(ui);
                row.setOrientation(LinearLayout.HORIZONTAL);
                row.setGravity(Gravity.CENTER_VERTICAL);
                row.setMinimumHeight(Theme.dp(ui, 52));
                row.setPadding(Theme.dp(ui, 4), Theme.dp(ui, 8), Theme.dp(ui, 4), Theme.dp(ui, 8));
                row.setBackground(SettingsUi.ripple(SettingsUi.rounded(ui, android.graphics.Color.TRANSPARENT, 10)));
                row.setClickable(true);
                row.setFocusable(true);
                boolean active = index == selected;
                TextView label = SettingsUi.text(ui, "", (int) Theme.TYPE_BODY, Theme.ink());
                label.setText(label(ui, items[index] == null ? "" : items[index]));
                label.setLineSpacing(0, 1.15f);
                label.setMaxLines(3);
                label.setPadding(0, 0, Theme.dp(ui, 8), 0);
                row.addView(label, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
                TextView check = SettingsUi.text(ui, active ? "✓" : "", (int) Theme.TYPE_SECTION, Theme.accent());
                check.setTypeface(Theme.medium());
                check.setGravity(Gravity.CENTER);
                check.setContentDescription(active ? "Selected" : null);
                row.addView(check, new LinearLayout.LayoutParams(Theme.dp(ui, 28), Theme.dp(ui, 28)));
                if (active) row.setContentDescription((items[index] == null ? "" : items[index]) + ", selected");
                row.setOnClickListener(v -> {
                    AlertDialog dialog = holder[0];
                    if (dialog != null && dialog.isShowing()) dialog.dismiss();
                    if (pick != null) pick.accept(index);
                });
                rows.addView(row, new LinearLayout.LayoutParams(-1, ViewGroup.LayoutParams.WRAP_CONTENT));
                if (position + 1 < visible.size()) {
                    View divider = new View(ui);
                    divider.setBackgroundColor(Theme.border());
                    LinearLayout.LayoutParams line = new LinearLayout.LayoutParams(-1, Math.max(1, Theme.dp(ui, 1)));
                    line.leftMargin = Theme.dp(ui, 4);
                    line.rightMargin = Theme.dp(ui, 4);
                    rows.addView(divider, line);
                }
            }
        };
        search.addTextChangedListener(new TextWatcher() {
            public void beforeTextChanged(CharSequence s, int start, int count, int after) {}
            public void onTextChanged(CharSequence s, int start, int before, int count) {}
            public void afterTextChanged(Editable s) { render[0].run(); }
        });

        AlertDialog dialog = new AlertDialog.Builder(ui).setView(sheet).create();
        holder[0] = dialog;
        dialog.setCanceledOnTouchOutside(true);
        close.setOnClickListener(v -> dialog.dismiss());
        DialogLifecycle.bind(activity, dialog, null);
        dialog.setOnShowListener(d -> {
            Window window = dialog.getWindow();
            if (window != null) {
                window.setGravity(Gravity.BOTTOM);
                window.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                window.setBackgroundDrawable(sheetBackground(activity));
                window.addFlags(WindowManager.LayoutParams.FLAG_DIM_BEHIND);
                window.setDimAmount(0.55f);
                window.setWindowAnimations(0);
            }
            render[0].run();
        });
        dialog.show();
        return dialog;
    }

    private static GradientDrawable sheetBackground(Context context) {
        GradientDrawable bg = new GradientDrawable();
        float r = Theme.dp(context, Theme.RADIUS_SHEET);
        bg.setCornerRadii(new float[]{r, r, r, r, 0, 0, 0, 0});
        bg.setColor(Theme.surface());
        bg.setStroke(Math.max(1, Theme.dp(context, 1)), Theme.border());
        return bg;
    }

    /** First line in ink, any detail line below it smaller and muted. */
    private static CharSequence label(Context context, String text) {
        int split = text.indexOf('\n');
        if (split < 0) return text;
        SpannableStringBuilder s = new SpannableStringBuilder(text);
        s.setSpan(new ForegroundColorSpan(Theme.ink()), 0, split, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new AbsoluteSizeSpan((int) Theme.TYPE_BODY, true), 0, split, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new ForegroundColorSpan(Theme.muted()), split, text.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        s.setSpan(new AbsoluteSizeSpan((int) Theme.TYPE_META, true), split, text.length(), Spanned.SPAN_EXCLUSIVE_EXCLUSIVE);
        return s;
    }

    private static final class MaxHeightScrollView extends ScrollView {
        private final int maxHeight;
        MaxHeightScrollView(Context context, int maxHeight) {
            super(context);
            this.maxHeight = Math.max(1, maxHeight);
        }
        @Override protected void onMeasure(int widthSpec, int heightSpec) {
            int limit = MeasureSpec.makeMeasureSpec(maxHeight, MeasureSpec.AT_MOST);
            super.onMeasure(widthSpec, limit);
        }
    }
}
