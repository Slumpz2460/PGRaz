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
        require(groups.size() == 4, "four collapsible sections");
        require(groups.get(QuickMenuCategories.MOVEMENT).equals(Arrays.asList(2, 5, 1, 6, 3, 14, 0, 4, 7)),
            "movement entries retain saved order");
        require(QuickMenuCategories.categoryFor(7) == QuickMenuCategories.MOVEMENT, "Teleport is Movement");
        require(groups.get(QuickMenuCategories.CATCH_GIFTS).equals(Arrays.asList(17, 16, 13, 15)),
            "catch and gift entries retain saved order");
        require(groups.get(QuickMenuCategories.OVERLAY).equals(Arrays.asList(9, 10, 12, 11, 18, 19)),
            "overlay entries retain saved order");
        require(groups.get(QuickMenuCategories.SYSTEM).equals(Arrays.asList(8, 20)),
            "account and Settings stay last in System");
        require(QuickMenuCategories.categoryFor(0) == QuickMenuCategories.MOVEMENT, "Map is Movement");
        require(QuickMenuCategories.categoryFor(13) == QuickMenuCategories.CATCH_GIFTS, "Auto throw is Catch & Gifts");
        require(QuickMenuCategories.categoryFor(10) == QuickMenuCategories.OVERLAY, "Automation is Overlay");
        require(QuickMenuCategories.categoryFor(12) == QuickMenuCategories.OVERLAY, "Hide overlay is Overlay");
        require(QuickMenuCategories.categoryFor(20) == QuickMenuCategories.SYSTEM, "Settings is System");
        System.out.println("PASS quick-menu category grouping and saved order");
    }
}
