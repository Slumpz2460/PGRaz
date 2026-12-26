package dev.pgrazor;

import java.util.Arrays;
import java.util.List;

public final class QuickMenuCategoriesTest {
    private static void require(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }

    public static void main(String[] args) {
        int[] customOrder = {17, 2, 5, 8, 16, 1, 6, 3, 14, 9, 13, 0, 15, 4, 10, 7, 12, 11, 18, 19};
        List<List<Integer>> groups = QuickMenuCategories.grouped(customOrder, 20);
        require(groups.size() == 6, "six collapsible sections");
        require(groups.get(QuickMenuCategories.MOVEMENT).equals(Arrays.asList(2, 5, 1, 6, 3, 14, 0, 4, 7)),
            "movement entries retain saved order");
        require(QuickMenuCategories.categoryFor(7) == QuickMenuCategories.MOVEMENT, "Teleport is Movement");
        require(QuickMenuCategories.categoryFor(14) == QuickMenuCategories.MOVEMENT, "Game map tap is Movement");
        require(groups.get(QuickMenuCategories.CATCHING).equals(Arrays.asList(17, 13, 11)),
            "catching entries retain saved order");
        require(QuickMenuCategories.categoryFor(13) == QuickMenuCategories.CATCHING, "Auto throw is Catching");
        require(QuickMenuCategories.categoryFor(17) == QuickMenuCategories.CATCHING, "Transfer catches is Catching");
        require(QuickMenuCategories.categoryFor(11) == QuickMenuCategories.CATCHING, "Research is Catching");
        require(groups.get(QuickMenuCategories.AUTOMATION).equals(Arrays.asList(16, 10)),
            "automation entries retain saved order");
        require(QuickMenuCategories.categoryFor(10) == QuickMenuCategories.AUTOMATION, "Automation is Automation");
        require(QuickMenuCategories.categoryFor(16) == QuickMenuCategories.AUTOMATION, "Shinies only is Automation");
        require(groups.get(QuickMenuCategories.EVENTS_GIFTING).equals(Arrays.asList(9, 15)),
            "events-gifting entries retain saved order");
        require(QuickMenuCategories.categoryFor(9) == QuickMenuCategories.EVENTS_GIFTING, "Events is Events-Gifting");
        require(QuickMenuCategories.categoryFor(15) == QuickMenuCategories.EVENTS_GIFTING, "Gifts is Events-Gifting");
        require(groups.get(QuickMenuCategories.OVERLAY_HUD).equals(Arrays.asList(12, 18, 19)),
            "overlay-HUD entries retain saved order");
        require(QuickMenuCategories.categoryFor(12) == QuickMenuCategories.OVERLAY_HUD, "Hide overlay is Overlay-HUD");
        require(QuickMenuCategories.categoryFor(18) == QuickMenuCategories.OVERLAY_HUD, "Mini window is Overlay-HUD");
        require(QuickMenuCategories.categoryFor(19) == QuickMenuCategories.OVERLAY_HUD, "HUD is Overlay-HUD");
        require(groups.get(QuickMenuCategories.SYSTEM).equals(Arrays.asList(8, 20)),
            "account and Settings stay last in System");
        require(QuickMenuCategories.categoryFor(0) == QuickMenuCategories.MOVEMENT, "Map is Movement");
        require(QuickMenuCategories.categoryFor(20) == QuickMenuCategories.SYSTEM, "Settings is System");
        // Every appended entry ID 0..19 routes to exactly one valid section.
        boolean[] routed = new boolean[20];
        for (int id = 0; id < 20; id++) {
            int category = QuickMenuCategories.categoryFor(id);
            require(category >= 0 && category < QuickMenuCategories.COUNT, "entry " + id + " routes to a section");
            routed[id] = true;
        }
        for (int id = 0; id < 20; id++) require(routed[id], "entry " + id + " is routed");
        // Settings is always appended last in System even when the saved order omits it.
        require(groups.get(QuickMenuCategories.SYSTEM).get(groups.get(QuickMenuCategories.SYSTEM).size() - 1) == 20,
            "Settings always last in System");
        System.out.println("PASS quick-menu category grouping and saved order");
    }
}
