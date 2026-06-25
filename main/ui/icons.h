#pragma once

#include "lvgl.h"

// Named icons used across the UI. Backed by app-local Material Symbols Rounded
// subsets generated as LVGL fonts.

LV_FONT_DECLARE(material_symbols_32);
LV_FONT_DECLARE(material_symbols_64);
LV_FONT_DECLARE(material_symbols_battery_44);

#define UI_ICON_FONT_M  (&material_symbols_32)
#define UI_ICON_FONT_L  (&material_symbols_64)
#define UI_ICON_FONT_BATTERY (&material_symbols_battery_44)

#define ICON_HOME           "\xEE\xA6\xB2"  // 0xE9B2 home
#define ICON_GRID           "\xEE\xA6\xB0"  // 0xE9B0 grid_view
#define ICON_BACK           "\xEE\x97\x84"  // 0xE5C4 arrow_back
#define ICON_CLOCK          "\xEE\xBF\x96"  // 0xEFD6 access_time
#define ICON_WIFI           "\xEE\x98\xBE"  // 0xE63E wifi
#define ICON_WIFI_OFF       "\xEE\x99\x88"  // 0xE648 wifi_off
#define ICON_WIFI_ALERT     "\xEE\xBC\x9B"  // 0xEF1B android_wifi_3_bar_alert
#define ICON_WIFI_OK        "\xEE\xBC\x96"  // 0xEF16 android_wifi_3_bar
#define ICON_REFRESH        "\xEE\x97\x95"  // 0xE5D5 refresh
#define ICON_ROTATE         "\xEF\x8B\x95"  // 0xF2D5 screen_rotation
#define ICON_SETTINGS       "\xEE\xA2\xB8"  // 0xE8B8 settings

#define ICON_BATTERY_ALERT  "\xEF\x8C\x86"  // 0xF306 battery_android_alert
#define ICON_BATTERY_20_40  "\xEF\x89\x96"  // 0xF256 battery_android_frame_2
#define ICON_BATTERY_40_60  "\xEF\x89\x94"  // 0xF254 battery_android_frame_4
#define ICON_BATTERY_60_99  "\xEF\x89\x92"  // 0xF252 battery_android_frame_6
#define ICON_BATTERY_FULL   "\xEF\x89\x8F"  // 0xF24F battery_android_frame_full
#define ICON_BATTERY_CHARGE "\xEF\x89\x90"  // 0xF250 battery_android_frame_bolt

#define ICON_SCENE_MORNING  "\xEE\x90\xB0"  // 0xE430 wb_sunny
#define ICON_SCENE_DAY      "\xEE\x94\x98"  // 0xE518 light_mode
#define ICON_SCENE_EVENING  "\xEE\x87\x86"  // 0xE1C6 wb_twilight
#define ICON_SCENE_NIGHT    "\xEF\x85\x99"  // 0xF159 bedtime
#define ICON_SCENE_PARTY    "\xEE\xA9\xA5"  // 0xEA65 celebration
#define ICON_SCENE_MOVIE    "\xEE\x9A\x84"  // 0xE684 movie
#define ICON_SCENE_AWAY     "\xEE\x95\xA6"  // 0xE566 directions_run
#define ICON_SCENE_READING  "\xEE\x99\xA6"  // 0xE666 auto_stories
#define ICON_SCENE_RELAX    "\xEE\x85\xAB"  // 0xE16B weekend (sofa)
#define ICON_SCENE_WORK     "\xEE\xA5\x83"  // 0xE943 work
#define ICON_SCENE_DINNER   "\xEE\x95\xAC"  // 0xE56C restaurant
#define ICON_SCENE_WORKOUT  "\xEE\xAD\x83"  // 0xEB43 fitness_center

#define ICON_DEV_LIGHT      "\xEE\xA4\x8F"  // 0xE90F lightbulb
#define ICON_DEV_LIGHT_OFF  "\xEE\xA6\xB8"  // 0xE9B8 light_off
#define ICON_DEV_FAN        "\xEF\x85\xA8"  // 0xF168 mode_fan
#define ICON_DEV_AC         "\xEF\xA2\xB5"  // 0xF8B5 climate_mini_split
#define ICON_DEV_BLINDS     "\xEE\x8A\x86"  // 0xE286 blinds
#define ICON_DEV_CURTAIN    "\xEE\xB0\x9E"  // 0xEC1E curtains
#define ICON_DEV_LIGHT_CEILING "\xEF\x80\xAA"  // 0xF02A light
#define ICON_DEV_LIGHT_NIGHT   "\xEF\x80\xBD"  // 0xF03D nightlight
#define ICON_DEV_LIGHT_FANCY   "\xEE\xA8\xA4"  // 0xEA24 emoji_objects (sparkle bulb)
#define ICON_DEV_THERMOSTAT    "\xEF\x81\xB6"  // 0xF076 thermostat

/* Shared between device and scene preset tables: table / dining pendant
 * lamp. Doubles as a lamp device icon and a "Dinner" scene icon. */
#define ICON_DINE_LAMP         "\xEF\x8A\x9B"  // 0xF29B dine_lamp

/* Additional device presets. */
#define ICON_DEV_LIGHT_FLOOR   "\xEE\x88\x9E"      // 0xE21E  floor_lamp
#define ICON_DEV_LIGHT_TABLE   "\xEE\x87\xB2"      // 0xE1F2  table_lamp
#define ICON_DEV_LIGHT_DOWN    "\xEF\x80\xAA"      // 0xF02A  hanging / downlight
/* 0xFFF75 lightstrip: Supplementary PUA codepoint (4-byte UTF-8). */
#define ICON_DEV_LIGHT_STRIP   "\xF3\xBF\xBD\xB5"  // 0xFFF75 lightstrip
#define ICON_DEV_OUTLET        "\xEE\xA1\x84"      // 0xE844  smart_outlet
#define ICON_DEV_LOCK          "\xEE\xA2\x99"      // 0xE899  lock
#define ICON_DEV_LOCK_OPEN     "\xEF\x99\x96"      // 0xF656  lock_open_right
#define ICON_DEV_BOLT          "\xEE\xA8\x8B"      // 0xEA0B  bolt (energy)
#define ICON_DEV_RVC           "\xF3\xBF\xBD\xAD"  // 0xFFF6D vacuum_2
#define ICON_DEV_RVC_ON        "\xF3\xBF\xBD\xAE"  // 0xFFF6E vacuum_2_on
#define ICON_DEV_SENSOR        "\xEE\x94\x9E"      // 0xE51E  sensors
