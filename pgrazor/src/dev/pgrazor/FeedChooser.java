package dev.pgrazor;

import android.app.Activity;
import android.app.AlertDialog;

/** The quick menu's Feeds entry: Nearby (the game's own map combined with every feed) a live feed service (each keeps its own sign-in) or Hot raids. */
final class FeedChooser {
    private FeedChooser() {}

    static void show(Activity activity) {
        String[] labels = {I18n.t("feedchooser_nearby"),
                           I18n.t("feedchooser_live"),
                           I18n.t("feedchooser_pogo"),
                           I18n.t("feedchooser_hot")};
        AlertDialog choose = ChoiceList.attach(Theme.builder(Theme.wrap(activity)).setTitle(I18n.t("feedchooser_title"))
            .setNegativeButton(I18n.t("cancel"), null).create(), labels, which -> {
                if (which == 0) NearbyDialog.show(activity);
                else if (which == 1) LiveFeedDialog.show(activity);
                else if (which == 2) PogoFeedDialog.show(activity); else HotRaidsDialog.show(activity);
            });
        DialogLifecycle.bind(activity, choose, null);
        // The full dialog styling, not just the button colours: it is what gives the window its
        // rounded surface. Without it the chooser opened on the platform's grey dialog background,
        // alone among the map dialogs, which all sit on the app surface.
        choose.setOnShowListener(d -> { Theme.applyPanelMinimumWidth(choose); Theme.chrome(choose); });
        choose.show();
    }
}
