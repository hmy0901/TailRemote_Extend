package com.hmy0901.tailremote.extend

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

data class SavedHost(
    val url: String,
    val label: String,
    val lastConnectedMs: Long
)

class ConnectionStore(context: Context) {

    private val prefs = context.getSharedPreferences("tailremote_extend_prefs", Context.MODE_PRIVATE)

    var keepScreenOn: Boolean
        get() = prefs.getBoolean("keep_screen_on", true)
        set(value) = prefs.edit().putBoolean("keep_screen_on", value).apply()

    var autoDownloadUpdates: Boolean
        get() = prefs.getBoolean("auto_download_updates", false)
        set(value) = prefs.edit().putBoolean("auto_download_updates", value).apply()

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

    fun getApprovedLanHosts(): Set<String> {
        return prefs.getStringSet("approved_lan_hosts", emptySet())?.toSet() ?: emptySet()
    }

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
                            lastConnectedMs = o.optLong("lastConnectedMs", 0L)
                        )
                    )
                }
            }
        } catch (_: Exception) {
            return emptyList()
        }
        return out.sortedByDescending { it.lastConnectedMs }
    }

    fun recordConnection(url: String, label: String = url) {
        val list = getHistory().filterNot { it.url.equals(url, ignoreCase = true) }.toMutableList()
        list.add(0, SavedHost(url = url, label = label, lastConnectedMs = System.currentTimeMillis()))
        val trimmed = list.take(12)
        val arr = JSONArray()
        for (item in trimmed) {
            arr.put(
                JSONObject()
                    .put("url", item.url)
                    .put("label", item.label)
                    .put("lastConnectedMs", item.lastConnectedMs)
            )
        }
        prefs.edit().putString("history_json", arr.toString()).apply()
    }

    fun removeHistory(url: String) {
        val filtered = getHistory().filterNot { it.url.equals(url, ignoreCase = true) }
        val arr = JSONArray()
        for (item in filtered) {
            arr.put(
                JSONObject()
                    .put("url", item.url)
                    .put("label", item.label)
                    .put("lastConnectedMs", item.lastConnectedMs)
            )
        }
        prefs.edit().putString("history_json", arr.toString()).apply()
    }
}
