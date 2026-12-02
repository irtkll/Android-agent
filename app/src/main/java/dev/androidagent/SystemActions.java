package dev.androidagent;

import android.Manifest;
import android.content.ContentResolver;
import android.content.ContentUris;
import android.content.ContentValues;
import android.content.Context;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.media.AudioManager;
import android.net.Uri;
import android.provider.AlarmClock;
import android.provider.CalendarContract;
import android.provider.Settings;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.TimeZone;

/**
 * 普通 App 权限就能直接调用的系统能力：音量、闹钟/计时器、日历日程。
 *
 * <p>不走 adb/root，也不依赖无障碍服务；日历需要用户授权
 * READ_CALENDAR/WRITE_CALENDAR 一次。宿主通过 device.control 的 system 请求
 * 进入这里。</p>
 */
public final class SystemActions {
    private static final int 日历权限请求码 = 0xCA1;

    private SystemActions() {
    }

    /** 不是 system 请求时返回 null，交回无障碍处理器。 */
    public static String handleIfSystem(String requestJson) {
        try {
            JSONObject request = new JSONObject(
                    requestJson == null ? "{}" : requestJson);
            if (!"system".equals(request.optString("op", ""))) {
                return null;
            }
            JSONObject params = request.optJSONObject("params");
            return handle(params == null ? new JSONObject() : params);
        } catch (Exception error) {
            return error("invalid_request", String.valueOf(error.getMessage()));
        }
    }

    private static String handle(JSONObject params) {
        Context context = AgentRuntimeHost.get().applicationContext();
        if (context == null) {
            return error("no_context", "App 还没有初始化");
        }
        String action = params.optString("action", "");
        try {
            switch (action) {
                case "volume_get":
                    return volumeGet(context, params);
                case "volume_set":
                    return volumeSet(context, params);
                case "volume_adjust":
                    return volumeAdjust(context, params);
                case "alarm_set":
                    return alarmSet(context, params);
                case "timer_set":
                    return timerSet(context, params);
                case "calendar_request":
                    return calendarRequest(context);
                case "calendar_list":
                    return calendarList(context);
                case "calendar_events":
                    return calendarEvents(context, params);
                case "calendar_add":
                    return calendarAdd(context, params);
                case "calendar_update":
                    return calendarUpdate(context, params);
                case "calendar_delete":
                    return calendarDelete(context, params);
                case "dial":
                    return dial(context, params);
                case "sms_compose":
                    return smsCompose(context, params);
                case "settings_open":
                    return settingsOpen(context, params);
                default:
                    return error("invalid_action",
                            "unsupported system action: " + action);
            }
        } catch (SecurityException denied) {
            return error("permission_denied", String.valueOf(denied.getMessage()));
        } catch (Exception failure) {
            return error("system_error", String.valueOf(failure.getMessage()));
        }
    }

    /* ---------------------------- 音量 ---------------------------- */

    private static AudioManager audio(Context context) {
        return (AudioManager) context.getSystemService(Context.AUDIO_SERVICE);
    }

    private static int streamOf(String name) {
        if ("ring".equals(name)) {
            return AudioManager.STREAM_RING;
        }
        if ("notification".equals(name)) {
            return AudioManager.STREAM_NOTIFICATION;
        }
        if ("alarm".equals(name)) {
            return AudioManager.STREAM_ALARM;
        }
        if ("system".equals(name)) {
            return AudioManager.STREAM_SYSTEM;
        }
        return AudioManager.STREAM_MUSIC;
    }

    private static String streamName(int stream) {
        switch (stream) {
            case AudioManager.STREAM_RING:
                return "ring";
            case AudioManager.STREAM_NOTIFICATION:
                return "notification";
            case AudioManager.STREAM_ALARM:
                return "alarm";
            case AudioManager.STREAM_SYSTEM:
                return "system";
            default:
                return "music";
        }
    }

    private static JSONObject volumeState(AudioManager manager, int stream)
            throws Exception {
        int level = manager.getStreamVolume(stream);
        int min = manager.getStreamMinVolume(stream);
        int max = manager.getStreamMaxVolume(stream);
        JSONObject value = new JSONObject();
        value.put("stream", streamName(stream));
        value.put("level", level);
        value.put("min", min);
        value.put("max", max);
        value.put("percent", max > min
                ? Math.round((level - min) * 100f / (max - min)) : 0);
        return value;
    }

    private static String volumeGet(Context context, JSONObject params)
            throws Exception {
        AudioManager manager = audio(context);
        if (manager == null) {
            return error("audio_unavailable", "AudioManager 不可用");
        }
        return ok(volumeState(manager, streamOf(
                params.optString("stream", "music"))));
    }

    private static String volumeSet(Context context, JSONObject params)
            throws Exception {
        AudioManager manager = audio(context);
        if (manager == null) {
            return error("audio_unavailable", "AudioManager 不可用");
        }
        int stream = streamOf(params.optString("stream", "music"));
        int min = manager.getStreamMinVolume(stream);
        int max = manager.getStreamMaxVolume(stream);
        int level;
        if (params.has("percent")) {
            int percent = Math.max(0, Math.min(100,
                    params.optInt("percent", 0)));
            level = min + Math.round((max - min) * percent / 100f);
        } else {
            level = params.optInt("level", manager.getStreamVolume(stream));
        }
        level = Math.max(min, Math.min(max, level));
        manager.setStreamVolume(stream, level, 0);
        return ok(volumeState(manager, stream));
    }

    private static String volumeAdjust(Context context, JSONObject params)
            throws Exception {
        AudioManager manager = audio(context);
        if (manager == null) {
            return error("audio_unavailable", "AudioManager 不可用");
        }
        int stream = streamOf(params.optString("stream", "music"));
        String direction = params.optString("direction", "up");
        manager.adjustStreamVolume(stream,
                "down".equals(direction)
                        ? AudioManager.ADJUST_LOWER : AudioManager.ADJUST_RAISE,
                0);
        return ok(volumeState(manager, stream));
    }

    /* ------------------------ 闹钟 / 计时器 ------------------------ */

    private static String alarmSet(Context context, JSONObject params)
            throws Exception {
        int hour = params.optInt("hour", -1);
        int minute = params.optInt("minute", -1);
        if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
            return error("invalid_time", "hour 0-23 and minute 0-59 are required");
        }
        Intent intent = new Intent(AlarmClock.ACTION_SET_ALARM);
        intent.putExtra(AlarmClock.EXTRA_HOUR, hour);
        intent.putExtra(AlarmClock.EXTRA_MINUTES, minute);
        intent.putExtra(AlarmClock.EXTRA_SKIP_UI,
                params.optBoolean("skip_ui", true));
        String message = params.optString("message", "");
        if (!message.isEmpty()) {
            intent.putExtra(AlarmClock.EXTRA_MESSAGE, message);
        }
        JSONArray days = params.optJSONArray("days");
        if (days != null && days.length() > 0) {
            ArrayList<Integer> values = new ArrayList<>();
            for (int index = 0; index < days.length(); index++) {
                int day = days.optInt(index, 0);
                if (day >= 1 && day <= 7) {
                    values.add(day);
                }
            }
            if (!values.isEmpty()) {
                intent.putExtra(AlarmClock.EXTRA_DAYS, values);
            }
        }
        if (params.has("vibrate")) {
            intent.putExtra("android.intent.extra.alarm.VIBRATE",
                    params.optBoolean("vibrate", true));
        }
        start(context, intent);
        JSONObject result = new JSONObject();
        result.put("started", true);
        result.put("hour", hour);
        result.put("minute", minute);
        result.put("skip_ui", params.optBoolean("skip_ui", true));
        return ok(result);
    }

    private static String timerSet(Context context, JSONObject params)
            throws Exception {
        int seconds = params.optInt("seconds", -1);
        if (seconds <= 0) {
            return error("invalid_length", "seconds must be positive");
        }
        Intent intent = new Intent(AlarmClock.ACTION_SET_TIMER);
        intent.putExtra(AlarmClock.EXTRA_LENGTH, seconds);
        intent.putExtra(AlarmClock.EXTRA_SKIP_UI,
                params.optBoolean("skip_ui", true));
        String message = params.optString("message", "");
        if (!message.isEmpty()) {
            intent.putExtra(AlarmClock.EXTRA_MESSAGE, message);
        }
        start(context, intent);
        JSONObject result = new JSONObject();
        result.put("started", true);
        result.put("seconds", seconds);
        result.put("skip_ui", params.optBoolean("skip_ui", true));
        return ok(result);
    }

    /* ---------------------------- 日历 ---------------------------- */

    private static boolean granted(Context context, String permission) {
        return context.checkSelfPermission(permission)
                == PackageManager.PERMISSION_GRANTED;
    }

    private static boolean calendarReadable(Context context) {
        return granted(context, Manifest.permission.READ_CALENDAR);
    }

    private static boolean calendarWritable(Context context) {
        return granted(context, Manifest.permission.WRITE_CALENDAR);
    }

    private static String calendarPermissionError(String action) {
        return error("permission_required",
                "permission_required: " + action +
                        " needs READ_CALENDAR/WRITE_CALENDAR; call " +
                        "device_system action=calendar_request, grant the " +
                        "dialog, then retry");
    }

    private static String calendarRequest(Context context) {
        NativeAgentActivity activity = AgentRuntimeHost.get().activity();
        if (activity == null || activity.isFinishing()) {
            return error("no_activity",
                    "打开 AndroidAgent 后再授权日历权限");
        }
        activity.runOnUiThread(() -> activity.requestPermissions(
                new String[]{Manifest.permission.READ_CALENDAR,
                        Manifest.permission.WRITE_CALENDAR},
                日历权限请求码));
        JSONObject result = new JSONObject();
        try {
            result.put("requested", true);
        } catch (Exception ignored) {
        }
        return ok(result);
    }

    private static String calendarList(Context context) throws Exception {
        if (!calendarReadable(context)) {
            return calendarPermissionError("calendar_list");
        }
        ContentResolver resolver = context.getContentResolver();
        String[] projection = {
                CalendarContract.Calendars._ID,
                CalendarContract.Calendars.CALENDAR_DISPLAY_NAME,
                CalendarContract.Calendars.ACCOUNT_NAME,
                CalendarContract.Calendars.ACCOUNT_TYPE,
                CalendarContract.Calendars.CALENDAR_ACCESS_LEVEL,
                CalendarContract.Calendars.CALENDAR_COLOR,
        };
        JSONArray calendars = new JSONArray();
        try (Cursor cursor = resolver.query(
                CalendarContract.Calendars.CONTENT_URI, projection,
                null, null,
                CalendarContract.Calendars.CALENDAR_DISPLAY_NAME + " ASC")) {
            if (cursor != null) {
                while (cursor.moveToNext() && calendars.length() < 100) {
                    int access = cursor.getInt(4);
                    JSONObject item = new JSONObject();
                    item.put("id", cursor.getLong(0));
                    item.put("name", cursor.getString(1));
                    item.put("account", cursor.getString(2));
                    item.put("account_type", cursor.getString(3));
                    item.put("access", access);
                    item.put("writable",
                            access >= CalendarContract.Calendars
                                    .CAL_ACCESS_CONTRIBUTOR);
                    item.put("color", cursor.getInt(5));
                    calendars.put(item);
                }
            }
        }
        JSONObject result = new JSONObject();
        result.put("calendars", calendars);
        return ok(result);
    }

    private static long writeCalendarId(ContentResolver resolver,
                                        Context context, JSONObject params)
            throws Exception {
        long calendarId = params.optLong("calendar_id", 0);
        if (calendarId > 0) {
            return calendarId;
        }
        String[] projection = {CalendarContract.Calendars._ID};
        try (Cursor cursor = resolver.query(
                CalendarContract.Calendars.CONTENT_URI, projection,
                CalendarContract.Calendars.CALENDAR_ACCESS_LEVEL + ">=?",
                new String[]{String.valueOf(
                        CalendarContract.Calendars.CAL_ACCESS_CONTRIBUTOR)},
                CalendarContract.Calendars._ID + " ASC")) {
            if (cursor != null && cursor.moveToFirst()) {
                return cursor.getLong(0);
            }
        }
        throw new IllegalStateException(
                "no writable calendar; pass calendar_id");
    }

    private static String calendarEvents(Context context, JSONObject params)
            throws Exception {
        if (!calendarReadable(context)) {
            return calendarPermissionError("calendar_events");
        }
        long begin = params.optLong("begin_ms",
                System.currentTimeMillis());
        long end = params.optLong("end_ms", begin + 7L * 86400000L);
        if (end <= begin) {
            return error("invalid_time", "end_ms must be after begin_ms");
        }
        Uri.Builder builder = CalendarContract.Instances.CONTENT_URI
                .buildUpon();
        ContentUris.appendId(builder, begin);
        ContentUris.appendId(builder, end);
        String[] projection = {
                CalendarContract.Instances.EVENT_ID,
                CalendarContract.Instances.TITLE,
                CalendarContract.Instances.BEGIN,
                CalendarContract.Instances.END,
                CalendarContract.Instances.ALL_DAY,
                CalendarContract.Instances.CALENDAR_ID,
                CalendarContract.Instances.DESCRIPTION,
                CalendarContract.Instances.EVENT_LOCATION,
        };
        JSONArray events = new JSONArray();
        try (Cursor cursor = context.getContentResolver().query(
                builder.build(), projection, null, null,
                CalendarContract.Instances.BEGIN + " ASC")) {
            if (cursor != null) {
                while (cursor.moveToNext() && events.length() < 100) {
                    JSONObject item = new JSONObject();
                    item.put("event_id", cursor.getLong(0));
                    item.put("title", cursor.getString(1));
                    item.put("begin_ms", cursor.getLong(2));
                    item.put("end_ms", cursor.getLong(3));
                    item.put("all_day", cursor.getInt(4) != 0);
                    item.put("calendar_id", cursor.getLong(5));
                    item.put("description", cursor.getString(6));
                    item.put("location", cursor.getString(7));
                    events.put(item);
                }
            }
        }
        JSONObject result = new JSONObject();
        result.put("events", events);
        return ok(result);
    }

    private static String calendarAdd(Context context, JSONObject params)
            throws Exception {
        if (!calendarWritable(context) || !calendarReadable(context)) {
            return calendarPermissionError("calendar_add");
        }
        String title = params.optString("title", "");
        long begin = params.optLong("begin_ms", -1);
        long end = params.optLong("end_ms", -1);
        if (title.isEmpty()) {
            return error("invalid_title", "title is required");
        }
        if (begin <= 0 || end <= begin) {
            return error("invalid_time",
                    "begin_ms and end_ms are required; end_ms > begin_ms");
        }
        ContentResolver resolver = context.getContentResolver();
        long calendarId = writeCalendarId(resolver, context, params);
        boolean allDay = params.optBoolean("all_day", false);
        int reminder = params.optInt("reminder_minutes", -1);
        ContentValues values = new ContentValues();
        values.put(CalendarContract.Events.CALENDAR_ID, calendarId);
        values.put(CalendarContract.Events.TITLE, title);
        values.put(CalendarContract.Events.DTSTART, begin);
        values.put(CalendarContract.Events.DTEND, end);
        values.put(CalendarContract.Events.EVENT_TIMEZONE,
                params.optString("timezone",
                        TimeZone.getDefault().getID()));
        values.put(CalendarContract.Events.ALL_DAY, allDay ? 1 : 0);
        values.put(CalendarContract.Events.HAS_ALARM, reminder >= 0 ? 1 : 0);
        putOptional(values, CalendarContract.Events.DESCRIPTION, params,
                "description");
        putOptional(values, CalendarContract.Events.EVENT_LOCATION, params,
                "location");
        Uri uri = resolver.insert(CalendarContract.Events.CONTENT_URI, values);
        if (uri == null) {
            return error("insert_failed", "calendar provider rejected event");
        }
        long eventId = ContentUris.parseId(uri);
        if (reminder >= 0) {
            addReminder(resolver, eventId, reminder);
        }
        JSONObject result = new JSONObject();
        result.put("event_id", eventId);
        result.put("calendar_id", calendarId);
        return ok(result);
    }

    private static String calendarUpdate(Context context, JSONObject params)
            throws Exception {
        if (!calendarWritable(context)) {
            return calendarPermissionError("calendar_update");
        }
        long eventId = params.optLong("event_id", -1);
        if (eventId <= 0) {
            return error("invalid_event", "event_id is required");
        }
        ContentValues values = new ContentValues();
        if (params.has("title")) {
            values.put(CalendarContract.Events.TITLE,
                    params.optString("title", ""));
        }
        if (params.has("begin_ms")) {
            values.put(CalendarContract.Events.DTSTART,
                    params.optLong("begin_ms", 0));
        }
        if (params.has("end_ms")) {
            values.put(CalendarContract.Events.DTEND,
                    params.optLong("end_ms", 0));
        }
        if (params.has("timezone")) {
            values.put(CalendarContract.Events.EVENT_TIMEZONE,
                    params.optString("timezone", ""));
        }
        if (params.has("all_day")) {
            values.put(CalendarContract.Events.ALL_DAY,
                    params.optBoolean("all_day", false) ? 1 : 0);
        }
        putOptional(values, CalendarContract.Events.DESCRIPTION, params,
                "description");
        putOptional(values, CalendarContract.Events.EVENT_LOCATION, params,
                "location");
        if (params.has("calendar_id")) {
            values.put(CalendarContract.Events.CALENDAR_ID,
                    params.optLong("calendar_id", 0));
        }
        if (values.size() == 0 && !params.has("reminder_minutes")) {
            return error("nothing_to_update", "no event fields were provided");
        }
        ContentResolver resolver = context.getContentResolver();
        int updated = values.size() == 0 ? 0 : resolver.update(
                CalendarContract.Events.CONTENT_URI, values,
                CalendarContract.Events._ID + "=?",
                new String[]{Long.toString(eventId)});
        if (params.has("reminder_minutes")) {
            resolver.delete(CalendarContract.Reminders.CONTENT_URI,
                    CalendarContract.Reminders.EVENT_ID + "=?",
                    new String[]{Long.toString(eventId)});
            int minutes = params.optInt("reminder_minutes", -1);
            if (minutes >= 0) {
                addReminder(resolver, eventId, minutes);
            }
        }
        JSONObject result = new JSONObject();
        result.put("event_id", eventId);
        result.put("updated", updated);
        return ok(result);
    }

    private static String calendarDelete(Context context, JSONObject params)
            throws Exception {
        if (!calendarWritable(context)) {
            return calendarPermissionError("calendar_delete");
        }
        long eventId = params.optLong("event_id", -1);
        if (eventId <= 0) {
            return error("invalid_event", "event_id is required");
        }
        int deleted = context.getContentResolver().delete(
                CalendarContract.Events.CONTENT_URI,
                CalendarContract.Events._ID + "=?",
                new String[]{Long.toString(eventId)});
        JSONObject result = new JSONObject();
        result.put("event_id", eventId);
        result.put("deleted", deleted);
        return ok(result);
    }

    private static void addReminder(ContentResolver resolver, long eventId,
                                    int minutes) {
        ContentValues reminder = new ContentValues();
        reminder.put(CalendarContract.Reminders.EVENT_ID, eventId);
        reminder.put(CalendarContract.Reminders.MINUTES, Math.max(0, minutes));
        reminder.put(CalendarContract.Reminders.METHOD,
                CalendarContract.Reminders.METHOD_ALERT);
        resolver.insert(CalendarContract.Reminders.CONTENT_URI, reminder);
    }

    private static void putOptional(ContentValues values, String column,
                                    JSONObject params, String key) {
        if (params.has(key)) {
            values.put(column, params.optString(key, ""));
        }
    }

    /* ---------------------- 拨号 / 短信 / 设置页 ---------------------- */

    private static String dial(Context context, JSONObject params)
            throws Exception {
        String number = params.optString("number", "");
        if (number.isEmpty()) {
            return error("invalid_number", "number is required");
        }
        Intent intent = new Intent(Intent.ACTION_DIAL,
                Uri.parse("tel:" + number));
        start(context, intent);
        return ok(new JSONObject().put("opened", true));
    }

    private static String smsCompose(Context context, JSONObject params)
            throws Exception {
        String number = params.optString("number", "");
        if (number.isEmpty()) {
            return error("invalid_number", "number is required");
        }
        Intent intent = new Intent(Intent.ACTION_SENDTO,
                Uri.parse("smsto:" + number));
        String body = params.optString("body", "");
        if (!body.isEmpty()) {
            intent.putExtra("sms_body", body);
        }
        start(context, intent);
        return ok(new JSONObject().put("opened", true));
    }

    private static String settingsOpen(Context context, JSONObject params)
            throws Exception {
        String page = params.optString("page", "settings");
        String action;
        switch (page) {
            case "wifi":
                action = Settings.ACTION_WIFI_SETTINGS;
                break;
            case "bluetooth":
                action = Settings.ACTION_BLUETOOTH_SETTINGS;
                break;
            case "apps":
                action = Settings.ACTION_APPLICATION_SETTINGS;
                break;
            case "notifications":
                action = Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS;
                break;
            case "accessibility":
                action = Settings.ACTION_ACCESSIBILITY_SETTINGS;
                break;
            case "sound":
                action = Settings.ACTION_SOUND_SETTINGS;
                break;
            case "display":
                action = Settings.ACTION_DISPLAY_SETTINGS;
                break;
            case "battery":
                action = Settings.ACTION_BATTERY_SAVER_SETTINGS;
                break;
            default:
                action = Settings.ACTION_SETTINGS;
                break;
        }
        start(context, new Intent(action));
        return ok(new JSONObject().put("opened", page));
    }

    /* ------------------------------ 工具 ------------------------------ */

    private static void start(Context context, Intent intent)
            throws Exception {
        intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
        NativeAgentActivity activity = AgentRuntimeHost.get().activity();
        if (activity != null && !activity.isFinishing()) {
            activity.startActivity(intent);
        } else {
            context.startActivity(intent);
        }
    }

    private static String ok(JSONObject result) {
        try {
            result.put("ok", true);
        } catch (Exception ignored) {
        }
        return result.toString();
    }

    private static String error(String code, String message) {
        JSONObject result = new JSONObject();
        try {
            result.put("ok", false);
            result.put("code", code);
            result.put("error", message == null ? code : message);
        } catch (Exception ignored) {
        }
        return result.toString();
    }
}
