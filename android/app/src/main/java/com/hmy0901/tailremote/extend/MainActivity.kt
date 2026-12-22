package com.hmy0901.tailremote.extend

import android.content.Intent
import android.net.Uri
import android.os.Bundle
import android.text.InputType
import android.view.View
import android.view.inputmethod.EditorInfo
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import java.io.File
import java.net.URI
import java.util.concurrent.Executors

/**
 * Pure native Android launcher screen for TailRemote_Extend v0.2.0-alpha.1.
 * ZERO WebView — validates hosts, authenticates Tailscale/LAN Direct, and launches ViewerActivity.
 */
class MainActivity : AppCompatActivity() {

    private lateinit var store: ConnectionStore
    private lateinit var updater: AppUpdater
    private val bg = Executors.newSingleThreadExecutor()

    private lateinit var hostUrlInput: EditText
    private lateinit var connectErrorText: TextView
    private lateinit var historyContainer: LinearLayout
    private lateinit var channelStableButton: Button
    private lateinit var channelBetaButton: Button
    private lateinit var updateStatusText: TextView
    private lateinit var installUpdateButton: Button

    private var lastUpdateCheck: AppUpdater.UpdateCheckResult? = null
    private var downloadedUpdateFile: File? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        store = ConnectionStore(this)
        setContentView(R.layout.activity_main)
        updater = AppUpdater(this)

        hostUrlInput = findViewById(R.id.hostUrlInput)
        connectErrorText = findViewById(R.id.connectErrorText)
        historyContainer = findViewById(R.id.historyContainer)
        channelStableButton = findViewById(R.id.channelStableButton)
        channelBetaButton = findViewById(R.id.channelBetaButton)
        updateStatusText = findViewById(R.id.updateStatusText)
        installUpdateButton = findViewById(R.id.installUpdateButton)

        findViewById<TextView>(R.id.brandSubtitle).text =
            getString(R.string.home_subtitle_fmt, BuildConfig.VERSION_NAME)

        bindControls()
        renderHistory()
        syncChannelButtons()
        runUpdateCheck(manual = false)
    }

    private fun bindControls() {
        findViewById<CheckBox>(R.id.autoExtendCheckbox).apply {
            isChecked = store.autoExtendOnConnect
            setOnCheckedChangeListener { _, checked -> store.autoExtendOnConnect = checked }
        }
        findViewById<CheckBox>(R.id.keepScreenOnCheckbox).apply {
            isChecked = store.keepScreenOn
            setOnCheckedChangeListener { _, checked -> store.keepScreenOn = checked }
        }
        findViewById<CheckBox>(R.id.autoReconnectCheckbox).apply {
            isChecked = store.autoReconnect
            setOnCheckedChangeListener { _, checked -> store.autoReconnect = checked }
        }
        findViewById<CheckBox>(R.id.autoDownloadCheckbox).apply {
            isChecked = store.autoDownloadUpdates
            setOnCheckedChangeListener { _, checked -> store.autoDownloadUpdates = checked }
        }

        findViewById<Button>(R.id.langToggleButton).setOnClickListener {
            store.language = if (store.language == "en") "zh-TW" else "en"
            Toast.makeText(
                this,
                if (store.language == "en") "Language: English (toolbar updates immediately)" else "語言：繁體中文（工具列即時切換）",
                Toast.LENGTH_SHORT
            ).show()
        }

        hostUrlInput.setOnEditorActionListener { _, actionId, _ ->
            if (actionId == EditorInfo.IME_ACTION_GO) {
                attemptConnect(hostUrlInput.text.toString())
                true
            } else false
        }
        findViewById<Button>(R.id.connectButton).setOnClickListener {
            attemptConnect(hostUrlInput.text.toString())
        }
        findViewById<Button>(R.id.tailscaleAppButton).setOnClickListener { launchExternalTailscale() }

        channelStableButton.setOnClickListener {
            store.updateChannel = UpdatePolicy.Channel.STABLE
            syncChannelButtons()
            runUpdateCheck(manual = true)
        }
        channelBetaButton.setOnClickListener {
            store.updateChannel = UpdatePolicy.Channel.BETA
            syncChannelButtons()
            runUpdateCheck(manual = true)
        }
        findViewById<Button>(R.id.checkUpdateButton).setOnClickListener { runUpdateCheck(manual = true) }
        installUpdateButton.setOnClickListener { confirmInstallUpdate() }
        findViewById<Button>(R.id.releaseHistoryButton).setOnClickListener { openBrowser(BuildConfig.RELEASES_URL) }
        findViewById<Button>(R.id.sourceLinkButton).setOnClickListener { openBrowser(BuildConfig.SOURCE_URL) }
        findViewById<Button>(R.id.codecDiagButton).setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Hardware Decoder Diagnostics")
                .setMessage(WebRtcCodecDiagnostics.formatReport())
                .setPositiveButton("OK", null)
                .show()
        }
    }

    private fun attemptConnect(rawInput: String) {
        connectErrorText.visibility = View.GONE
        val validation = HostAllowlist.normalizeAndValidate(rawInput, store.getApprovedLanHosts())
        if (!validation.allowed) {
            val candidateHost = try {
                val withScheme = if (rawInput.contains("://")) rawInput.trim() else "https://${rawInput.trim()}"
                URI(withScheme).host?.lowercase() ?: ""
            } catch (_: Exception) { "" }
            if (HostAllowlist.isPrivateLanIpv4(candidateHost)) {
                val isHttp = rawInput.trim().startsWith("http://", ignoreCase = true)
                val msg = if (isHttp) {
                    "Allow private LAN Direct HTTP signaling to $candidateHost? Passcode authentication is required and video/audio/input remain encrypted with WebRTC DTLS-SRTP."
                } else {
                    "Trust private LAN HTTPS host $candidateHost? TLS certificate validation remains strictly enforced."
                }
                AlertDialog.Builder(this)
                    .setTitle("Trust Private LAN Host?")
                    .setMessage(msg)
                    .setPositiveButton("Trust & Connect") { _, _ ->
                        store.approveLanHost(candidateHost)
                        attemptConnect(rawInput)
                    }
                    .setNegativeButton("Cancel", null)
                    .show()
                return
            }
            connectErrorText.text = validation.reason
            connectErrorText.visibility = View.VISIBLE
            return
        }

        probeAndLaunch(validation.originKey, validation.normalizedUrl)
    }

    private fun probeAndLaunch(originKey: String, normalizedUrl: String, knownCookie: String = "") {
        connectErrorText.visibility = View.GONE
        bg.execute {
            val api = HostApiClient(originKey).apply { directCookie = knownCookie }
            val st = api.fetchStatus()
            runOnUiThread {
                if (st.authRequired) {
                    showPasscodeDialog(originKey, normalizedUrl)
                    return@runOnUiThread
                }
                if (!st.ok) {
                    connectErrorText.text = "Cannot reach host: ${st.error}"
                    connectErrorText.visibility = View.VISIBLE
                    return@runOnUiThread
                }
                store.recordConnection(normalizedUrl, st.hostName.ifEmpty { normalizedUrl })
                renderHistory()
                startActivity(
                    Intent(this, ViewerActivity::class.java).apply {
                        putExtra(ViewerActivity.EXTRA_ORIGIN_KEY, originKey)
                        putExtra(ViewerActivity.EXTRA_DIRECT_COOKIE, api.directCookie)
                        putExtra(ViewerActivity.EXTRA_HOST_NAME, st.hostName)
                    }
                )
            }
        }
    }

    private fun showPasscodeDialog(originKey: String, normalizedUrl: String) {
        val input = EditText(this).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_VARIATION_PASSWORD
            hint = "Host Direct passcode"
        }
        AlertDialog.Builder(this)
            .setTitle("LAN Direct Authentication")
            .setMessage("Enter the passcode shown in the Windows Host panel for $originKey:")
            .setView(input)
            .setPositiveButton("Sign In") { _, _ ->
                val pw = input.text.toString().trim()
                bg.execute {
                    val api = HostApiClient(originKey)
                    val (ok, err) = api.authenticateDirect(pw)
                    runOnUiThread {
                        if (!ok) {
                            connectErrorText.text = err
                            connectErrorText.visibility = View.VISIBLE
                        } else {
                            probeAndLaunch(originKey, normalizedUrl, api.directCookie)
                        }
                    }
                }
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun renderHistory() {
        historyContainer.removeAllViews()
        val list = store.getHistory()
        if (list.isEmpty()) {
            historyContainer.addView(
                TextView(this).apply {
                    text = if (store.language == "en") "No saved hosts yet." else "尚無連線紀錄。"
                    setTextColor(0xFF71717A.toInt())
                    textSize = 12f
                }
            )
            return
        }
        for (item in list) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                setPadding(0, 6, 0, 6)
            }
            val connectBtn = Button(this).apply {
                text = (if (item.favorite) "★ " else "") + item.label
                isAllCaps = false
                textSize = 12.5f
                setTextColor(0xFFF4F5F8.toInt())
                setBackgroundColor(0xFF1F2430.toInt())
                layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener {
                    hostUrlInput.setText(item.url)
                    attemptConnect(item.url)
                }
            }
            val favBtn = Button(this).apply {
                text = if (item.favorite) "★" else "☆"
                setTextColor(if (item.favorite) 0xFFFACC15.toInt() else 0xFF9CA3AF.toInt())
                setBackgroundColor(0xFF1A1E28.toInt())
                layoutParams = LinearLayout.LayoutParams(104, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    marginStart = 6
                }
                setOnClickListener {
                    store.toggleFavorite(item.url)
                    renderHistory()
                }
            }
            val delBtn = Button(this).apply {
                text = "×"
                setTextColor(0xFFF87171.toInt())
                setBackgroundColor(0xFF1A1E28.toInt())
                layoutParams = LinearLayout.LayoutParams(96, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    marginStart = 6
                }
                setOnClickListener {
                    store.removeHistory(item.url)
                    renderHistory()
                }
            }
            row.addView(connectBtn)
            row.addView(favBtn)
            row.addView(delBtn)
            historyContainer.addView(row)
        }
    }

    private fun syncChannelButtons() {
        val isBeta = store.updateChannel == UpdatePolicy.Channel.BETA
        channelStableButton.setBackgroundColor(if (!isBeta) 0xFF2563EB.toInt() else 0xFF242936.toInt())
        channelStableButton.setTextColor(0xFFFFFFFF.toInt())
        channelBetaButton.setBackgroundColor(if (isBeta) 0xFF2563EB.toInt() else 0xFF242936.toInt())
        channelBetaButton.setTextColor(0xFFFFFFFF.toInt())
    }

    private fun runUpdateCheck(manual: Boolean) {
        val channel = store.updateChannel
        updateStatusText.text = "Checking ${channel.wire} channel…"
        installUpdateButton.visibility = View.GONE
        bg.execute {
            val res = updater.checkForUpdate(BuildConfig.VERSION_NAME, channel)
            lastUpdateCheck = res
            downloadedUpdateFile = null
            runOnUiThread {
                when {
                    !res.ok -> updateStatusText.text = if (manual) "Check failed: ${res.error}" else "Current: v${BuildConfig.VERSION_NAME} (${channel.wire})"
                    !res.updateAvailable -> updateStatusText.text = "Up to date: v${BuildConfig.VERSION_NAME} (${channel.wire})"
                    else -> {
                        updateStatusText.text = "Update available: v${res.version} (ECDSA P-256 verified ✓)"
                        installUpdateButton.visibility = View.VISIBLE
                    }
                }
            }
            if (res.ok && res.updateAvailable && store.autoDownloadUpdates) {
                val dl = updater.downloadAndVerifyApk(res)
                if (dl.ok && dl.apkFile != null) {
                    downloadedUpdateFile = dl.apkFile
                    runOnUiThread {
                        updateStatusText.text = "Ready to install: v${res.version} (SHA-256 verified ✓)"
                    }
                }
            }
        }
    }

    private fun confirmInstallUpdate() {
        val info = lastUpdateCheck ?: return
        if (!info.ok || !info.updateAvailable || !info.signatureVerified) return
        AlertDialog.Builder(this)
            .setTitle("Install Verified Update")
            .setMessage("Install TailRemote_Extend v${info.version}?\n• ECDSA P-256 signature verified\n• SHA-256 verified before installer handoff")
            .setPositiveButton("Install") { _, _ ->
                installUpdateButton.isEnabled = false
                bg.execute {
                    val ready = downloadedUpdateFile?.takeIf { it.exists() }
                    val dl = if (ready != null) AppUpdater.DownloadResult(true, ready) else updater.downloadAndVerifyApk(info)
                    runOnUiThread {
                        installUpdateButton.isEnabled = true
                        if (!dl.ok || dl.apkFile == null) {
                            updateStatusText.text = "Update failed: ${dl.error}"
                            return@runOnUiThread
                        }
                        downloadedUpdateFile = dl.apkFile
                        startActivity(updater.buildInstallIntent(dl.apkFile))
                    }
                }
            }
            .setNegativeButton("Later", null)
            .show()
    }

    private fun launchExternalTailscale() {
        val pkg = "com.tailscale.ipn"
        val intent = packageManager.getLaunchIntentForPackage(pkg)
        if (intent != null) startActivity(intent)
        else openBrowser("https://play.google.com/store/apps/details?id=$pkg")
    }

    private fun openBrowser(url: String) {
        try { startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url))) } catch (_: Exception) {}
    }

    override fun onDestroy() {
        bg.shutdownNow()
        super.onDestroy()
    }
}
