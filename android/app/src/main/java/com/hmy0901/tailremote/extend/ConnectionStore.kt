package com.hmy0901.tailremote.extend

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject
import java.util.UUID

data class SavedHost(
    val url: String,
    val label: String,
    val lastConnectedMs: Long,
    val favorite: Boolean = false
)

class ConnectionStore(context: Context) {

    private val prefs = context.getSharedPreferences("tailremote_extend_prefs", Context.MODE_PRIVATE)

    val clientId: String
        get() {
            val existing = prefs.getString("client_id", null)
            if (!existing.isNullOrBlank()) return existing
            val fresh = "android-native-${UUID.randomUUID().toString().take(12)}"
            prefs.edit().putString("client_id", fresh).apply()
            return fresh
        }

    var keepScreenOn: Boolean
        get() = prefs.getBoolean("keep_screen_on", true)
        set(value) = prefs.edit().putBoolean("keep_screen_on", value).apply()

    var autoReconnect: Boolean
        get() = prefs.getBoolean("auto_reconnect", true)
        set(value) = prefs.edit().putBoolean("auto_reconnect", value).apply()

    var autoExtendOnConnect: Boolean
        get() = prefs.getBoolean("auto_extend_on_connect", true)
        set(value) = prefs.edit().putBoolean("auto_extend_on_connect", value).apply()

    var autoDownloadUpdates: Boolean
        get() = prefs.getBoolean("auto_download_updates", false)
        set(value) = prefs.edit().putBoolean("auto_download_updates", value).apply()

    var language: String
        get() = prefs.getString("language", "zh-TW") ?: "zh-TW"
        set(value) = prefs.edit().putString("language", value).apply()

    var touchMode: String
        get() = prefs.getString("touch_mode", "rdp") ?: "rdp"
        set(value) = prefs.edit().putString("touch_mode", value).apply()

    var teamViewerSensitivity: Float
        get() = prefs.getFloat("tv_sensitivity", 1.15f).coerceIn(0.3f, 3.0f)
        set(value) = prefs.edit().putFloat("tv_sensitivity", value.coerceIn(0.3f, 3.0f)).apply()

    var teamViewerAccel: Boolean
        get() = prefs.getBoolean("tv_accel", true)
        set(value) = prefs.edit().putBoolean("tv_accel", value).apply()

    var followCursor: Boolean
        get() = prefs.getBoolean("follow_cursor", true)
        set(value) = prefs.edit().putBoolean("follow_cursor", value).apply()

    var preferredFps: Int
        get() = prefs.getInt("preferred_fps", 60)
        set(value) = prefs.edit().putInt("preferred_fps", value).apply()

    var perfProfile: String
        get() = prefs.getString("perf_profile", "low-latency") ?: "low-latency"
        set(value) = prefs.edit().putString("perf_profile", value).apply()

    var preferH265: Boolean
        get() = prefs.getBoolean("prefer_h265", true)
        set(value) = prefs.edit().putBoolean("prefer_h265", value).apply()

    var toolbarDock: String
        get() = prefs.getString("toolbar_dock", "top") ?: "top"
        set(value) = prefs.edit().putString("toolbar_dock", value).apply()

    var updateChannel: UpdatePolicy.Channel
        get() {
            val defaultChannel = if (BuildConfig.VERSION_NAME.contains("-")) {
                UpdatePolicy.Channel.BETA
            } else {
                UpdatePolicy.Channel.STABLE
            }
            return UpdatePolicy.Channel.fromString(prefs.getString("update_channel", null), defaultChannel)
        }
        set(value) = prefs.edit().putString("update_channel", value.wire).apply()

    fun getApprovedLanHosts(): Set<String> =
        prefs.getStringSet("approved_lan_hosts", emptySet())?.toSet() ?: emptySet()

    fun approveLanHost(host: String) {
        val next = getApprovedLanHosts().toMutableSet()
        next.add(host.lowercase())
        prefs.edit().putStringSet("approved_lan_hosts", next).apply()
    }

    fun getHistory(): List<SavedHost> {
        val raw = prefs.getString("history_json", "[]") ?: "[]"
        val out = mutableListOf<SavedHost>()
        try {
            val arr = JSONArray(raw)
            for (i in 0 until arr.length()) {
                val o = arr.optJSONObject(i) ?: continue
                val url = o.optString("url", "")
                if (url.isNotEmpty()) {
                    out.add(
                        SavedHost(
                            url = url,
                            label = o.optString("label", url),
                            lastConnectedMs = o.optLong("lastConnectedMs", 0L),
                            favorite = o.optBoolean("favorite", false)
                        )
                    )
                }
            }
        } catch (_: Exception) {
            return emptyList()
        }
        return out.sortedWith(compareByDescending<SavedHost> { it.favorite }.thenByDescending { it.lastConnectedMs })
    }

    fun recordConnection(url: String, label: String = url) {
        val existing = getHistory().firstOrNull { it.url.equals(url, ignoreCase = true) }
        val list = getHistory().filterNot { it.url.equals(url, ignoreCase = true) }.toMutableList()
        list.add(
            0,
            SavedHost(
                url = url,
                label = if (label != url) label else (existing?.label ?: url),
                lastConnectedMs = System.currentTimeMillis(),
                favorite = existing?.favorite ?: false
            )
        )
        saveHistory(list.take(20))
    }

    fun toggleFavorite(url: String): Boolean {
        var newState = false
        val next = getHistory().map {
            if (it.url.equals(url, ignoreCase = true)) {
                newState = !it.favorite
                it.copy(favorite = newState)
            } else {
                it
            }
        }
        saveHistory(next)
        return newState
    }

    fun removeHistory(url: String) {
        saveHistory(getHistory().filterNot { it.url.equals(url, ignoreCase = true) })
    }

    private fun saveHistory(list: List<SavedHost>) {
        val arr = JSONArray()
        for (item in list) {
            arr.put(
                JSONObject()
                    .put("url", item.url)
                    .put("label", item.label)
                    .put("lastConnectedMs", item.lastConnectedMs)
                    .put("favorite", item.favorite)
            )
        }
        prefs.edit().putString("history_json", arr.toString()).apply()
    }
}
