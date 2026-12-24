package dev.pgrazor;

import java.util.*;
import org.json.*;

/** Validation is completed before any settings are written. No credential stores are accepted. */
public final class SettingsBackupRules {
    public static final String[] SETTINGS=("incenseBirdAuto skipTeleportConfirm concealUsername bulkTransferSpecials concealUsernameText autoRocketTargets autoRocketGruntTypes autoRocketMaxBattles autoRocketWalk autoRocketMaxDistanceKm autoRocketTransferRules autoMaxTierMask autoMaxBosses autoMaxMaxBattles autoMaxMinPlayers autoMaxWalk autoMaxMaxDistanceKm autoMaxStation autoMaxCollect autoGymRadiusM autoGymMaxGyms autoGymWalk autoGymDeploy autoGymFeed ezDailiesSteps ezBuddyCycle ezBuddyTag giftBatchFullBag giftBatchPinPostcards autoRaidTierMask autoRaidBosses autoRaidBossLimits autoRaidMaxRaids autoRaidStopOnShiny autoRaidMinPlayers autoRaidWaitSeconds autoRaidMaxDistanceKm autoRaidWalk autoRaidFreePass autoRaidPremiumPass autoRaidRazzBerry autoRaidGoldenRazzBerry quickMenuHidden quickMenuOrder uiScalePercent ui_language locationSpoofing idleWalking darkTheme acrylicUi quickMenuIconsOnly joystickVisible spawnBooster giftOptions vgpOverlay vgpStatusOverlay vgpStopOnCooldown vgpTimerMinutes vgpOptions buddyBerry autoIncubate incubateLongest eggPreview cooldownOverlay cooldownExtraMin localTimeOverlay encounterCounter encounterOverlay autoBerry berryPriority encounterBerry battleOptions gymRepeatEnabled raidPremiumCatch rocketOptions itemTransfer itemRules itemLimits quickSpin autoLuckyEgg autoStarPiece autoTransfer transferProtect transferProtectSplit transferProtectShadow transferProtectMax transferKeepIv transferKeepLevel transferKeepAll transferOverlay transferKeepSpecies evolveTransferEnabled evolveTransferMode evolveTransferStages evolveTransferMaxCandy evolveTransferSpecies autoDismiss throwAr curve grade throwVariety mapTap ivCatch ivOwned ivCatchFormat ivOwnedFormat storageIv storageIvFormat catchChance catchPreview autoBall autoBallTarget autoThrow autoThrowOnMap blockNonShiny areaCatch radiusSpin showRewards pvpKeepLeagues pvpGreatRank pvpUltraRank pvpMasterRank skipCutscenes friendLevelUpLuckyEgg routeGiftExchange batteryLowRes batteryFps20 batteryLowQuality batteryNoWorld proximityPocketMode shundoWalk shundoFeed shundoLive shundoPogo shundoSpecies shundoGap shundoMaxKm shundoMinIv shundoCatchAll shundoBackgrounds shundoExtraMin shundoLiveInterval shundoLiveArea shinyScan shinyScanSpeed shinyScanSpecies shinyScanDailyLimit shinyScanNotify shinyScanStopWalk shinyScanHold smartBattle smartHealEnabled smartHealWhen smartHealThreshold smartHealRevive smartHealFull autoPurifyEnabled autoPurifySkipHighIv autoPurifySkipPvp autoPurifyDustReserve autoPurifyCandyReserve smartCatchEnabled smartCatchBall smartCatchMaxBall smartCatchBerry smartCatchPremium smartCatchPremiumIv smartCatchPremiumRare smartCatchHighCp smartCatchHighLevel smartCatchGrade smartCatchVariety smartCatchSpeed smartCatchShinyOnly smartCatchBackgroundOnly smartCatchCurve smartCatchSpinGyms smartCatchAutoBall smartCatchAutoBallTarget smartCatchCandySpecies smartCatchCatchSpecies vgpTriggerEnabled vgpTriggerMetric vgpTriggerWindow vgpTriggerOff vgpTriggerOn gymAutomationDeploy gymAutomationFeed gymAutomationSpin gymAutomationOverlay gymAutomationFallback gymAutomationFeedRemote gymAutomationTag gymAutomationNanabReserve gymAutomationRazzReserve buddyEmotionOverlay buddyEmotionEnabled buddyEmotionBerry buddyEmotionBerries buddyEmotionReserve buddyEmotionGifts throwAlwaysHit researchClaim researchRemove researchCatch researchClaimSpecial researchClaimTimed researchClaimOther researchTasks researchTaskSnapshot researchTaskThrow researchTaskBerry researchTaskEvolve researchSelected researchCatalog researchCatalogFormat joystickRadius vgpTriggerEncountersHourEnabled vgpTriggerEncountersHourOff vgpTriggerEncountersHourOn vgpTriggerEncountersDayEnabled vgpTriggerEncountersDayOff vgpTriggerEncountersDayOn vgpTriggerEncountersWeekEnabled vgpTriggerEncountersWeekOff vgpTriggerEncountersWeekOn vgpTriggerCatchesHourEnabled vgpTriggerCatchesHourOff vgpTriggerCatchesHourOn vgpTriggerCatchesDayEnabled vgpTriggerCatchesDayOff vgpTriggerCatchesDayOn vgpTriggerCatchesWeekEnabled vgpTriggerCatchesWeekOff vgpTriggerCatchesWeekOn vgpTriggerStopsHourEnabled vgpTriggerStopsHourOff vgpTriggerStopsHourOn vgpTriggerStopsDayEnabled vgpTriggerStopsDayOff vgpTriggerStopsDayOn vgpTriggerStopsWeekEnabled vgpTriggerStopsWeekOff vgpTriggerStopsWeekOn").split(" ");
    private static final Set<String> BOOLEANS=new HashSet<>(Arrays.asList(("ezBuddyCycle incenseBirdAuto skipTeleportConfirm concealUsername bulkTransferSpecials giftBatchFullBag giftBatchPinPostcards autoRocketWalk autoRocketTransferRules autoMaxWalk autoMaxStation autoMaxCollect autoGymWalk autoGymDeploy autoGymFeed autoRaidStopOnShiny autoRaidWalk autoRaidFreePass autoRaidPremiumPass autoRaidRazzBerry autoRaidGoldenRazzBerry locationSpoofing idleWalking darkTheme acrylicUi quickMenuIconsOnly joystickVisible spawnBooster vgpOverlay vgpStatusOverlay vgpStopOnCooldown autoIncubate incubateLongest eggPreview cooldownOverlay localTimeOverlay encounterCounter encounterOverlay encounterBerry gymRepeatEnabled raidPremiumCatch itemTransfer quickSpin autoLuckyEgg autoStarPiece autoTransfer transferKeepAll transferOverlay evolveTransferEnabled autoDismiss throwAr curve ivCatch ivOwned catchChance catchPreview autoBall autoThrow autoThrowOnMap blockNonShiny radiusSpin showRewards skipCutscenes friendLevelUpLuckyEgg routeGiftExchange batteryLowRes batteryFps20 batteryLowQuality batteryNoWorld proximityPocketMode shundoWalk shundoFeed shundoLive shundoPogo shundoCatchAll shundoBackgrounds shinyScan shinyScanNotify shinyScanStopWalk shinyScanHold smartBattle smartHealEnabled smartHealRevive smartHealFull autoPurifyEnabled autoPurifySkipHighIv autoPurifySkipPvp smartCatchEnabled smartCatchPremium smartCatchPremiumIv smartCatchPremiumRare smartCatchCurve smartCatchSpinGyms smartCatchAutoBall smartCatchShinyOnly smartCatchBackgroundOnly vgpTriggerEnabled gymAutomationDeploy gymAutomationFeed gymAutomationSpin gymAutomationOverlay gymAutomationFallback gymAutomationFeedRemote buddyEmotionOverlay buddyEmotionEnabled buddyEmotionGifts throwAlwaysHit researchClaim researchRemove researchCatch researchClaimSpecial researchClaimTimed researchClaimOther researchTasks researchTaskSnapshot researchTaskThrow researchTaskBerry researchTaskEvolve vgpTriggerEncountersHourEnabled vgpTriggerEncountersDayEnabled vgpTriggerEncountersWeekEnabled vgpTriggerCatchesHourEnabled vgpTriggerCatchesDayEnabled vgpTriggerCatchesWeekEnabled vgpTriggerStopsHourEnabled vgpTriggerStopsDayEnabled vgpTriggerStopsWeekEnabled").split(" ")));
    private static void require(boolean yes,String message)throws JSONException{if(!yes)throw new JSONException(message);}
    private static double number(Object o,double min,double max,String label)throws JSONException{
        require(o instanceof Number,I18n.format("backup_err_invalid_value",label));double n=((Number)o).doubleValue();require(Double.isFinite(n)&&n>=min&&n<=max,I18n.format("backup_err_invalid_value",label));return n;
    }
    private static void integer(Object o,int max,String label)throws JSONException{double n=number(o,0,max,label);require(n==Math.rint(n),I18n.format("backup_err_invalid_value",label));}
    private static void bool(Object o,String label)throws JSONException{require(o instanceof Boolean,I18n.format("backup_err_invalid_value",label));}
    /** Quick menu entries that can be hidden and reordered; equals Control.QUICK_MENU_ENTRIES (checked by the tests). */
    static final int QUICK_MENU_ENTRIES=19;
    // Comma-separated quick menu entry IDs, each at most once. Missing IDs are filled in on load.
    private static void quickMenuOrder(String value)throws JSONException{
        if(value.isEmpty())return;
        String[] parts=value.split(",",-1);require(parts.length<=QUICK_MENU_ENTRIES,I18n.t("backup_err_quick_menu_order"));
        boolean[] seen=new boolean[QUICK_MENU_ENTRIES];
        for(String part:parts){
            int id;try{id=Integer.parseInt(part);}catch(NumberFormatException e){throw new JSONException(I18n.t("backup_err_quick_menu_order"));}
            require(id>=0&&id<QUICK_MENU_ENTRIES&&!seen[id],I18n.t("backup_err_quick_menu_order"));seen[id]=true;
        }
    }
    public static void validate(JSONObject root)throws JSONException{
        require("PGRazor settings".equals(root.optString("format")),I18n.t("backup_err_unsupported"));
        require(number(root.get("version"),1,1,I18n.t("backup_label_version"))==1,I18n.t("backup_err_unsupported"));
        double speed=number(root.get("speedKmh"),0,MotionEngine.MAX_SPEED_KMH,I18n.t("backup_label_speed"));require(MotionEngine.validSpeed(speed),I18n.t("backup_err_speed"));
        JSONObject settings=root.getJSONObject("settings");
        for(String key:keys(settings))setting(key,settings.get(key));
        JSONObject preferences=root.getJSONObject("preferences");
        for(String scope:keys(preferences)){JSONObject group=preferences.getJSONObject(scope);
            require(Arrays.asList("pgrazor-map","pgrazor-overlays","pgrazor-saved-places-v1","pgrazor-livefeed","gym-itinerary-v1").contains(scope),I18n.t("backup_err_unknown_group"));
            for(String key:keys(group))preference(scope,key,group.get(key));
        }
    }
    /**
     * Takes every value an import would refuse out of a new backup and returns their names, so that one bad
     * value costs only itself and not the whole export.
     */
    public static List<String> removeInvalid(JSONObject root)throws JSONException{
        List<String> removed=new ArrayList<>();
        JSONObject settings=root.getJSONObject("settings"),preferences=root.getJSONObject("preferences");
        for(String key:keys(settings))try{setting(key,settings.get(key));}catch(JSONException|RuntimeException bad){settings.remove(key);removed.add(key);}
        for(String scope:keys(preferences)){JSONObject group=preferences.getJSONObject(scope);
            for(String key:keys(group))try{preference(scope,key,group.get(key));}catch(JSONException|RuntimeException bad){group.remove(key);removed.add(key);}
        }
        return removed;
    }
    private static List<String> keys(JSONObject object){List<String> out=new ArrayList<>();for(Iterator<String> it=object.keys();it.hasNext();)out.add(it.next());return out;}
    private static final Set<String> ALLOWED=new HashSet<>(Arrays.asList(SETTINGS));
    private static void setting(String key,Object raw)throws JSONException{
        require(ALLOWED.contains(key),I18n.format("backup_err_unknown_setting",key));require(raw instanceof String,I18n.format("backup_err_invalid_setting",key));String value=(String)raw;
        if(BOOLEANS.contains(key)){require(value.equals("true")||value.equals("false"),I18n.format("backup_err_invalid_value",key));return;}
        if(key.equals("ui_language")){require(Arrays.asList("auto","en","pt-BR","ru","zh").contains(value),I18n.t("backup_err_language"));return;}
        if(key.equals("buddyEmotionBerries")){require(BuddyEmotionPreferences.validBerries(value),I18n.t("backup_err_buddy_berry_priority"));return;}
        if(key.equals("itemRules")||key.equals("itemLimits")){itemRules(value);return;}
        if(key.equals("transferKeepSpecies")||key.equals("evolveTransferSpecies")){keepSpecies(value);return;}
        if(key.equals("shinyScanSpecies")){try{AutoRaidPreferences.normalizeBosses(value);}catch(IllegalArgumentException invalid){throw new JSONException(I18n.t("backup_err_scanner_species"));}return;}
        if(key.equals("autoMaxBosses")){try{AutoRaidPreferences.normalizeBosses(value);}catch(IllegalArgumentException invalid){throw new JSONException(invalid.getMessage());}return;}
        if(key.equals("autoRaidBosses")){try{AutoRaidPreferences.normalizeBosses(value);}catch(IllegalArgumentException invalid){throw new JSONException(invalid.getMessage());}return;}
        if(key.equals("autoRaidBossLimits")){try{AutoRaidPreferences.normalizeBossLimits(value,null);}catch(IllegalArgumentException invalid){throw new JSONException(invalid.getMessage());}return;}
        if(key.equals("shundoMaxKm")){require(java.util.Arrays.asList("0","1","5","10","25","50","100","500").contains(value),I18n.t("backup_err_sniper_max_distance"));return;}
        if(key.equals("shundoMinIv")){require(value.equals("100")||value.equals("90")||value.equals("80")||value.equals("0"),I18n.t("backup_err_sniper_min_iv"));return;}
        if(key.equals("shundoGap")){require(value.equals("0")||value.equals("10")||value.equals("30")||value.equals("60")||value.equals("90"),I18n.t("backup_err_sniper_teleport_gap"));return;}
        if(key.equals("shundoLiveInterval")){require(value.equals("30")||value.equals("60")||value.equals("180")||value.equals("300")||value.equals("600"),I18n.t("backup_err_sniper_live_refresh"));return;}
        if(key.equals("shundoLiveArea")){require(value.equals("world")||value.matches("(na|sa|eu|af|as|oc)(,(na|sa|eu|af|as|oc)){0,4}"),I18n.t("backup_err_sniper_live_area"));return;}
        if(key.equals("shundoSpecies")){keepSpecies(value);require(value.isEmpty()||value.split(",").length<=500,I18n.t("backup_err_sniper_species_too_many"));return;}
        if(key.equals("smartCatchCandySpecies")){keepSpecies(value);require(value.isEmpty()||value.split(",").length<=200,I18n.t("backup_err_candy_species_too_many"));return;}
        if(key.equals("smartCatchCatchSpecies")){keepSpecies(value);require(value.isEmpty()||value.split(",").length<=200,I18n.t("backup_err_catch_species_too_many"));return;}
        if(key.equals("quickMenuOrder")){quickMenuOrder(value);return;}
        if(key.equals("ezBuddyTag")){try{require(GymAutomationPreferences.normalizedTag(value).equals(value),I18n.t("backup_err_buddy_tag"));}catch(IllegalArgumentException invalid){throw new JSONException(I18n.t("backup_err_buddy_tag"));}return;}
        if(key.equals("gymAutomationTag")){try{require(GymAutomationPreferences.normalizedTag(value).equals(value),I18n.t("backup_err_defender_tag"));}catch(IllegalArgumentException invalid){throw new JSONException(I18n.t("backup_err_defender_tag"));}return;}
        if(key.equals("researchSelected")){researchTemplates(value);return;}
        if(key.equals("researchCatalog")){researchCatalog(value);return;}
        if(key.equals("researchCatalogFormat")){require(value.equals("2"),I18n.t("backup_err_research_task_list"));return;}
        if(key.equals("berryPriority")){try{BerryPriority.parse(value);}catch(IllegalArgumentException invalid){throw new JSONException(I18n.t("backup_err_berry_priorities"));}return;}
        if(key.equals("concealUsernameText")){require(!value.isEmpty()&&value.length()<=24,I18n.t("backup_err_replacement_name"));for(int i=0;i<value.length();i++){char c=value.charAt(i);require((c>='0'&&c<='9')||(c>='A'&&c<='Z')||(c>='a'&&c<='z'),I18n.t("backup_err_replacement_name"));}return;}
        // "0" is the off value of backups made before VGP+ took an ordered berry list.
        if(key.equals("smartCatchBerry")){if(value.equals("0"))return;try{BerryPriority.parse(value,BerryPriority::validVgpId);}catch(IllegalArgumentException invalid){throw new JSONException(I18n.t("backup_err_smart_catch_berry"));}return;}
        int n;try{n=Integer.parseInt(value);}catch(NumberFormatException e){throw new JSONException(I18n.format("backup_err_invalid_value",key));}
        if(key.equals("shinyScanSpeed")){require(n>=0&&n<=2,I18n.t("backup_err_scanner_speed"));return;}
        if(key.equals("shinyScanDailyLimit")){require(n==0||n==2000||n==5000||n==8000,I18n.t("backup_err_scanner_daily_limit"));return;}
        if(key.equals("autoRocketTargets")){require(n==0||n==1,I18n.t("backup_err_rocket_battles"));return;}
        if(key.equals("autoRocketGruntTypes")){require(n>=1&&n<=AutoRocketPreferences.GRUNTS_ALL,I18n.t("backup_err_rocket_grunt_types"));return;}
        if(key.equals("autoRocketMaxBattles")){require(n>=AutoRocketPreferences.MAX_BATTLES_MIN&&n<=AutoRocketPreferences.MAX_BATTLES_MAX,I18n.t("backup_err_rocket_battle_count"));return;}
        if(key.equals("autoRocketMaxDistanceKm")){require(n==0||n==1||n==2||n==5||n==10,I18n.t("backup_err_rocket_distance"));return;}
        if(key.equals("ezDailiesSteps")){require(n>=0&&n<=511,I18n.t("backup_err_ez_dailies_choice"));return;}
        if(key.equals("autoMaxTierMask")){require(n>=1&&n<=AutoMaxPreferences.TIER_MASK_ALL,I18n.t("backup_err_max_battles"));return;}
        if(key.equals("autoMaxMaxBattles")){require(n>=AutoMaxPreferences.MAX_BATTLES_MIN&&n<=AutoMaxPreferences.MAX_BATTLES_MAX,I18n.t("backup_err_max_battle_count"));return;}
        if(key.equals("autoMaxMinPlayers")){require(n>=AutoMaxPreferences.MIN_PLAYERS_MIN&&n<=AutoMaxPreferences.MIN_PLAYERS_MAX,I18n.t("backup_err_max_trainers"));return;}
        if(key.equals("autoMaxMaxDistanceKm")){require(AutoMaxPreferences.validDistance(n),I18n.t("backup_err_max_distance"));return;}
        if(key.equals("autoGymRadiusM")){require(AutoGymPreferences.validRadius(n),I18n.t("backup_err_gym_area"));return;}
        if(key.equals("autoGymMaxGyms")){require(n>=AutoGymPreferences.MAX_GYMS_MIN&&n<=AutoGymPreferences.MAX_GYMS_MAX,I18n.t("backup_err_gym_count"));return;}
        if(key.equals("autoRaidTierMask")){require(n>=0&&n<=127,I18n.t("backup_err_raid_tiers"));return;}
        if(key.equals("autoRaidMaxRaids")){require(n>=1&&n<=300,I18n.t("backup_err_raid_count"));return;}
        if(key.equals("autoRaidMinPlayers")){require(n>=1&&n<=20,I18n.t("backup_err_raid_players"));return;}
        if(key.equals("autoRaidWaitSeconds")){require(n>=15&&n<=120,I18n.t("backup_err_raid_wait"));return;}
        if(key.equals("autoRaidMaxDistanceKm")){require(AutoRaidPreferences.validDistance(n),I18n.t("backup_err_raid_distance"));return;}
        if(key.equals("quickMenuHidden")){require(n>=0&&n<(1<<QUICK_MENU_ENTRIES),I18n.t("backup_err_quick_menu_visibility"));return;}
        if(key.equals("uiScalePercent")){require(n==25||n==50||n==75||n==100,I18n.t("backup_err_ui_scale"));return;}
        // cooldownExtraMin: v0.3.21 only, kept so its backups still import (nothing reads it now).
        if(key.equals("cooldownExtraMin")||key.equals("shundoExtraMin")){require(n==0||n==1||n==2||n==3||n==5,I18n.t("backup_err_extra_wait"));return;}
        if(key.equals("areaCatch")){require(n==0||n==15||n==30||n==50,I18n.t("backup_err_area_catch_radius"));return;}
        if(key.equals("joystickRadius")){require(n==0||(n>=32&&n<=96),I18n.t("backup_err_joystick_radius"));return;}
        if(key.equals("buddyBerry")||key.equals("autoBerry")){require(n==0||n==701||n==703||n==705||n==706||n==707||(n==708&&key.equals("autoBerry")),I18n.t("backup_err_berry"));return;}
        if(key.equals("buddyEmotionBerry")){require(n==0||n==701||n==703||n==705,I18n.t("backup_err_buddy_emotion_berry"));return;}
        if(key.equals("buddyEmotionReserve")){require(n>=0&&n<=1000,I18n.t("backup_err_buddy_emotion_reserve"));return;}
        if(key.equals("gymAutomationNanabReserve")||key.equals("gymAutomationRazzReserve")){require(n>=0&&n<=1000,I18n.t("backup_err_gym_berry_reserve"));return;}
        if(key.equals("vgpOptions")){require(n>=0&&n<=15,I18n.t("backup_err_autopilot_options"));return;}
        if(key.equals("vgpTimerMinutes")){require(n==0||n==15||n==30||n==60||n==90||n==120||n==180||n==240,I18n.t("backup_err_autopilot_timer"));return;}
        if(key.equals("smartCatchBall")||key.equals("smartCatchMaxBall")){require(n>=1&&n<=3,I18n.t("backup_err_smart_catch_ball"));return;}
        if(key.equals("smartCatchHighCp")){require(n>=0&&n<=10000,I18n.t("backup_err_high_cp"));return;}
        if(key.equals("smartCatchHighLevel")){require(n>=0&&n<=50,I18n.t("backup_err_high_level"));return;}
        if(key.equals("autoBallTarget")||key.equals("smartCatchAutoBallTarget")){require(n>=1&&n<=99,I18n.t("backup_err_auto_ball_target"));return;}
        if(key.equals("vgpTriggerMetric")){require(n>=0&&n<=2,I18n.t("backup_err_trigger_count"));return;}
        if(key.equals("vgpTriggerWindow")){require(n==0||n==1,I18n.t("backup_err_trigger_period"));return;}
        if(key.startsWith("vgpTrigger")&&key.endsWith("Off")){require(n>=1&&n<=VgpTriggerPreferences.MAX,I18n.t("backup_err_trigger_off"));return;}
        if(key.startsWith("vgpTrigger")&&key.endsWith("On")){require(n>=0&&n<=VgpTriggerPreferences.MAX,I18n.t("backup_err_trigger_on"));return;}
        if(key.equals("smartCatchSpeed")){require(n>=0&&n<=5,I18n.t("backup_err_smart_catch_speed"));return;}
        if(key.equals("smartCatchGrade")){require(n>=0&&n<=3,I18n.t("backup_err_smart_catch_grade"));return;}
        if(key.equals("throwVariety")||key.equals("smartCatchVariety")){require(n>=0&&n<=3,I18n.t("backup_err_throw_variety"));return;}
        if(key.equals("smartHealWhen")){require(n>=0&&n<=2,I18n.t("backup_err_heal_schedule"));return;}
        if(key.equals("smartHealThreshold")){require(n==25||n==50||n==75||n==100,I18n.t("backup_err_heal_threshold"));return;}
        if(key.equals("autoPurifyDustReserve")||key.equals("autoPurifyCandyReserve")){require(n>=0&&n<=2000000000,I18n.t("backup_err_auto_purify_reserve"));return;}
        if(key.equals("transferKeepIv")){require(n>=0&&n<=100,I18n.t("backup_err_transfer_iv"));return;}
        if(key.equals("transferKeepLevel")){require(n>=0&&n<=50,I18n.t("backup_err_transfer_level"));return;}
        if(key.equals("evolveTransferMode")){require(n==0||n==1,I18n.t("backup_err_evolve_mode"));return;}
        if(key.equals("evolveTransferStages")){require(n==1||n==2,I18n.t("backup_err_evolve_stages"));return;}
        if(key.equals("evolveTransferMaxCandy")){require(n==0||n==12||n==25||n==50||n==100||n==200,I18n.t("backup_err_evolve_candy"));return;}
        if(key.equals("pvpKeepLeagues")){require(n>=0&&n<=7,I18n.t("backup_err_pvp_leagues"));return;}
        if(key.equals("pvpGreatRank")||key.equals("pvpUltraRank")||key.equals("pvpMasterRank")){require(n>=1&&n<=4096,I18n.t("backup_err_pvp_rank"));return;}
        int max=key.equals("battleOptions")?1023:key.equals("transferProtect")?8191:key.equals("transferProtectSplit")||key.equals("transferProtectShadow")||key.equals("transferProtectMax")?1:key.equals("grade")?3:key.equals("mapTap")?3:key.equals("storageIv")||key.equals("storageIvFormat")||key.equals("ivCatchFormat")||key.equals("ivOwnedFormat")?4:7;
        require(n>=0&&n<=max,I18n.format("backup_err_invalid_value",key));
    }
    private static void preference(String scope,String key,Object value)throws JSONException{
        if(scope.equals("gym-itinerary-v1")){
            require(key.equals("entries")&&value instanceof String,I18n.t("backup_err_gym_list"));
            try{GymItinerary.saved((String)value);}catch(IllegalArgumentException e){throw new JSONException(I18n.t("backup_err_gym_list"));}
        }
        else if(scope.equals("pgrazor-map")){require(Arrays.asList("Stops","Gyms","Raids").contains(key),I18n.t("backup_err_unknown_map_setting"));bool(value,key);}
        else if(scope.equals("pgrazor-overlays")){require(Arrays.asList("cooldown.fx","cooldown.fy","vgp.fx","vgp.fy","transfer.fx","transfer.fy","gym-feed.fx","gym-feed.fy","local-time.fx","local-time.fy","nearby.fx","nearby.fy","automation.fx","automation.fy","buddy-emotion.fx","buddy-emotion.fy","catch-chance.fx","catch-chance.fy","encounters.fx","encounters.fy","game-routes.fx","game-routes.fy","shiny.fx","shiny.fy","shundo.fx","shundo.fy").contains(key),I18n.t("backup_err_unknown_overlay_setting"));number(value,0,1,key);}
        else if(scope.equals("pgrazor-saved-places-v1")){require(key.equals("places")&&value instanceof String,I18n.t("backup_err_favorites"));places((String)value);}
        else if(key.equals("category"))integer(value,5,key);
        else if(key.equals("radius"))integer(value,3,key);
        else if(key.equals("minIv"))integer(value,3,key);
        else if(key.equals("myShinies"))bool(value,key);
        else if(key.equals("nearbySources"))integer(value,7,key);
        else if(key.equals("nearbyShow"))integer(value,63,key);
        else if(key.equals("nearbyMinIv"))integer(value,100,key);
        else if(key.equals("nearbyOverlay"))integer(value,2,key);
        else if(key.equals("nearbyOverlayAlpha"))integer(value,100,key);
        else if(key.equals("nearbyOverlayTap"))integer(value,2,key);
        else if(key.matches("nearbyOverlay[WH][12]"))integer(value,4000,key);
        else if(key.equals("filters_v1")||key.equals("filter_presets_v1")){
            require(value instanceof String&&((String)value).length()<=150000,I18n.t("backup_err_feed_filters"));
            Object parsed=new JSONTokener((String)value).nextValue();require(parsed instanceof JSONObject||parsed instanceof JSONArray,I18n.t("backup_err_feed_filters"));
            require(parsed instanceof JSONObject,I18n.t("backup_err_feed_filters"));
            if(key.equals("filters_v1"))LiveFeedFilters.fromJson((JSONObject)parsed);
            else{
                JSONObject presets=(JSONObject)parsed;require(presets.length()<=25,I18n.t("backup_err_too_many_presets"));
                for(Iterator<String> names=presets.keys();names.hasNext();){String name=names.next();require(!name.trim().isEmpty()&&name.length()<=40,I18n.t("backup_err_preset_name"));LiveFeedFilters.fromJson(presets.getJSONObject(name));}
            }
        }else throw new JSONException(I18n.t("backup_err_unknown_feed_setting"));
    }
    // Field research task templates picked for auto-delete (as ResearchPreferences keeps them).
    private static void researchTemplates(String value)throws JSONException{
        if(value.isEmpty())return;
        String[] parts=value.split(",",-1);require(parts.length<=ResearchPreferences.MAX_TEMPLATES,I18n.t("backup_err_research_tasks_too_many"));Set<String> seen=new HashSet<>();
        for(String t:parts)require(ResearchPreferences.validTemplate(t)&&seen.add(t),I18n.t("backup_err_research_task"));
    }
    // The research tasks seen so far ("template<TAB>task<TAB>reward[<TAB>category]" lines), so an import
    // lists the picked tasks without visiting stops to see them again (issue #117).
    private static void researchCatalog(String value)throws JSONException{
        if(value.isEmpty())return;
        String[] lines=value.split("\n",-1);require(lines.length<=ResearchPreferences.MAX_TEMPLATES,I18n.t("backup_err_research_tasks_too_many"));
        Set<String> seen=new HashSet<>();
        for(String line:lines){
            String[] parts=line.split("\t",-1);
            require((parts.length==3||parts.length==4)&&ResearchPreferences.validTemplate(parts[0])&&seen.add(parts[0]),I18n.t("backup_err_research_task_list"));
            for(int i=1;i<parts.length;i++)require(parts[i].length()<=ResearchPreferences.MAX_TEXT&&parts[i].indexOf('\r')<0,I18n.t("backup_err_research_task_list"));
        }
    }
    private static void keepSpecies(String value)throws JSONException{
        require(value.length()<=10000,I18n.t("backup_err_keep_list_too_large"));Set<Integer> ids=new HashSet<>();
        if(value.isEmpty())return;
        for(String token:value.split(",",-1)){require(token.matches("[1-9][0-9]{0,3}"),I18n.t("backup_err_keep_species"));int id=Integer.parseInt(token);require(id>=1&&id<=2000&&ids.add(id),I18n.t("backup_err_keep_species"));}
        require(ids.size()<=2000,I18n.t("backup_err_keep_species_too_many"));
    }
    private static void itemRules(String value)throws JSONException{
        require(value.length()<=30000,I18n.t("backup_err_item_limits_too_large"));Set<Integer> ids=new HashSet<>();
        for(String row:value.split(";")){if(row.isEmpty())continue;require(row.matches("[0-9]{1,7}:[0-9]{1,6}"),I18n.t("backup_err_item_limit"));String[] pair=row.split(":");int id=Integer.parseInt(pair[0]),cap=Integer.parseInt(pair[1]);require(id>0&&cap<=100000&&ids.add(id),I18n.t("backup_err_item_limit"));}
    }
    private static void places(String value)throws JSONException{
        require(value.length()<=65536,I18n.t("backup_err_favorites_too_many"));JSONArray list=new JSONArray(value);require(list.length()<=50,I18n.t("backup_err_favorites_too_many"));Set<String> ids=new HashSet<>(),names=new HashSet<>();
        for(int i=0;i<list.length();i++){JSONObject p=list.getJSONObject(i);String id=p.getString("id"),name=p.getString("name");require(!id.isEmpty()&&id.length()<=64&&ids.add(id),I18n.t("backup_err_favorite_id"));require(!name.trim().isEmpty()&&name.length()<=40&&names.add(name.trim().toLowerCase(Locale.ROOT)),I18n.t("backup_err_favorite_name"));number(p.get("latitude"),-90,90,I18n.t("backup_label_fav_lat"));number(p.get("longitude"),-180,180,I18n.t("backup_label_fav_lon"));}
    }
}
