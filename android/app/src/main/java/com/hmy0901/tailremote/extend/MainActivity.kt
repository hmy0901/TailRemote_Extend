package com.hmy0901.tailremote.extend

import android.annotation.SuppressLint
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.ConnectivityManager
import android.net.Network
import android.net.Uri
import android.net.http.SslError
import android.os.Bundle
import android.view.InputDevice
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.EditorInfo
import android.webkit.JavascriptInterface
import android.webkit.PermissionRequest
import android.webkit.SslErrorHandler
import android.webkit.WebChromeClient
import android.webkit.WebResourceRequest
import android.webkit.WebSettings
import android.webkit.WebView
import android.webkit.WebViewClient
import android.widget.Button
import android.widget.CheckBox
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.OnBackPressedCallback
import androidx.appcompat.app.AlertDialog
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import java.io.File
import java.net.URI
import java.util.concurrent.Executors

class MainActivity : AppCompatActivity() {

    private lateinit var store: ConnectionStore
    private lateinit var updater: AppUpdater
    private val bgExecutor = Executors.newSingleThreadExecutor()

    private lateinit var homeContainer: View
    private lateinit var viewerContainer: View
    private lateinit var webView: WebView
    private lateinit var hostUrlInput: EditText
    private lateinit var connectErrorText: TextView
    private lateinit var historyContainer: LinearLayout
    private lateinit var keepScreenOnCheckbox: CheckBox
    private lateinit var autoDownloadCheckbox: CheckBox
    private lateinit var channelStableButton: Button
    private lateinit var channelBetaButton: Button
    private lateinit var updateStatusText: TextView
    private lateinit var installUpdateButton: Button

    @Volatile
    private var activeOriginKey: String? = null
    @Volatile
    private var activeStreaming: Boolean = false
    private var lastUpdateCheck: AppUpdater.UpdateCheckResult? = null
    private var downloadedUpdateFile: File? = null
    private var networkCallback: ConnectivityManager.NetworkCallback? = null

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(R.layout.activity_main)

        store = ConnectionStore(this)
        updater = AppUpdater(this)

        homeContainer = findViewById(R.id.homeContainer)
        viewerContainer = findViewById(R.id.viewerContainer)
        webView = findViewById(R.id.viewerWebView)
        hostUrlInput = findViewById(R.id.hostUrlInput)
        connectErrorText = findViewById(R.id.connectErrorText)
        historyContainer = findViewById(R.id.historyContainer)
        keepScreenOnCheckbox = findViewById(R.id.keepScreenOnCheckbox)
        autoDownloadCheckbox = findViewById(R.id.autoDownloadCheckbox)
        channelStableButton = findViewById(R.id.channelStableButton)
        channelBetaButton = findViewById(R.id.channelBetaButton)
        updateStatusText = findViewById(R.id.updateStatusText)
        installUpdateButton = findViewById(R.id.installUpdateButton)

        val signingLabel = if (BuildConfig.HAS_RELEASE_SIGNING) "Release-Signed" else "Unsigned Test Build"
        findViewById<TextView>(R.id.brandSubtitle).text =
            "v${BuildConfig.VERSION_NAME} · $signingLabel · AGPL-3.0"

        configureWebView()
        preferHighRefreshDisplayMode()
        bindHomeControls()
        registerNetworkRecovery()

        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                if (viewerContainer.visibility == View.VISIBLE) {
                    exitViewer()
                } else {
                    finish()
                }
            }
        })

        renderHistory()
        syncChannelButtons()
        // Startup update check (non-blocking, respects selected Stable/Beta channel).
        runUpdateCheck(manual = false)
    }

    @SuppressLint("SetJavaScriptEnabled")
    private fun configureWebView() {
        val settings: WebSettings = webView.settings
        settings.javaScriptEnabled = true
        settings.domStorageEnabled = true
        settings.mediaPlaybackRequiresUserGesture = false
        settings.supportZoom()
        settings.builtInZoomControls = false
        settings.displayZoomControls = false
        settings.useWideViewPort = true
        settings.loadWithOverviewMode = true
        settings.mixedContentMode = WebSettings.MIXED_CONTENT_NEVER_ALLOW
        // Strict filesystem & bridge hardening
        settings.allowFileAccess = false
        settings.allowContentAccess = false
        @Suppress("DEPRECATION")
        settings.allowFileAccessFromFileURLs = false
        @Suppress("DEPRECATION")
        settings.allowUniversalAccessFromFileURLs = false
        settings.javaScriptCanOpenWindowsAutomatically = false
        settings.setSupportMultipleWindows(false)
        settings.safeBrowsingEnabled = true

        webView.setLayerType(View.LAYER_TYPE_HARDWARE, null)
        webView.addJavascriptInterface(TrustedJsBridge(), "TailRemoteExtendAndroid")

        webView.webChromeClient = object : WebChromeClient() {
            override fun onPermissionRequest(request: PermissionRequest) {
                val origin = request.origin?.toString()
                if (!HostAllowlist.isSameTrustedOrigin(origin, activeOriginKey)) {
                    request.deny()
                    return
                }
                val allowed = request.resources.filter {
                    it == PermissionRequest.RESOURCE_AUDIO_CAPTURE ||
                        it == PermissionRequest.RESOURCE_VIDEO_CAPTURE
                }
                if (allowed.isNotEmpty()) {
                    request.grant(allowed.toTypedArray())
                } else {
                    request.deny()
                }
            }
        }

        webView.webViewClient = object : WebViewClient() {
            override fun shouldOverrideUrlLoading(view: WebView, request: WebResourceRequest): Boolean {
                val target = request.url?.toString() ?: return true
                if (HostAllowlist.isSameTrustedOrigin(target, activeOriginKey)) {
                    return false
                }
                // Allow explicitly opening GitHub repository/release links in external browser only.
                if (target.startsWith("https://github.com/${UpdatePolicy.UPDATE_REPO}")) {
                    openExternalBrowser(target)
                    return true
                }
                Toast.makeText(
                    this@MainActivity,
                    "Blocked navigation to untrusted origin.",
                    Toast.LENGTH_SHORT
                ).show()
                return true
            }

            override fun onReceivedSslError(view: WebView, handler: SslErrorHandler, error: SslError) {
                // SECURITY: Never bypass TLS certificate errors.
                handler.cancel()
                runOnUiThread {
                    exitViewer()
                    showConnectError("TLS certificate validation failed (${error.primaryError}). Connection refused for your security.")
                }
            }
        }

        // S Pen & external mouse hover/pointer passthrough cleanly inside WebView.
        webView.setOnGenericMotionListener { _, event ->
            val isStylusOrMouse = event.isFromSource(InputDevice.SOURCE_STYLUS) ||
                event.isFromSource(InputDevice.SOURCE_MOUSE)
            if (isStylusOrMouse && event.action == MotionEvent.ACTION_HOVER_MOVE) {
                // Let WebView process native pointermove/hover events without stealing them.
                false
            } else {
                false
            }
        }
    }

    private fun bindHomeControls() {
        keepScreenOnCheckbox.isChecked = store.keepScreenOn
        keepScreenOnCheckbox.setOnCheckedChangeListener { _, checked ->
            store.keepScreenOn = checked
            applyKeepScreenOn()
        }

        autoDownloadCheckbox.isChecked = store.autoDownloadUpdates
        autoDownloadCheckbox.setOnCheckedChangeListener { _, checked ->
            store.autoDownloadUpdates = checked
        }

        hostUrlInput.setOnEditorActionListener { _, actionId, _ ->
            if (actionId == EditorInfo.IME_ACTION_GO) {
                attemptConnect(hostUrlInput.text.toString())
                true
            } else {
                false
            }
        }

        findViewById<Button>(R.id.connectButton).setOnClickListener {
            attemptConnect(hostUrlInput.text.toString())
        }

        findViewById<Button>(R.id.tailscaleAppButton).setOnClickListener {
            launchExternalTailscaleApp()
        }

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

        findViewById<Button>(R.id.checkUpdateButton).setOnClickListener {
            runUpdateCheck(manual = true)
        }

        installUpdateButton.setOnClickListener {
            confirmAndInstallUpdate()
        }

        findViewById<Button>(R.id.releaseHistoryButton).setOnClickListener {
            openExternalBrowser(BuildConfig.RELEASES_URL)
        }
        findViewById<Button>(R.id.sourceLinkButton).setOnClickListener {
            openExternalBrowser(BuildConfig.SOURCE_URL)
        }
        findViewById<Button>(R.id.codecDiagButton).setOnClickListener {
            AlertDialog.Builder(this)
                .setTitle("Hardware Decoder Diagnostics")
                .setMessage(WebRtcCodecDiagnostics.formatReport())
                .setPositiveButton("OK", null)
                .show()
        }

        findViewById<Button>(R.id.exitViewerButton).setOnClickListener {
            exitViewer()
        }
    }

    private fun attemptConnect(rawInput: String) {
        connectErrorText.visibility = View.GONE
        val validation = HostAllowlist.normalizeAndValidate(rawInput, store.getApprovedLanHosts())
        if (!validation.allowed) {
            // If the user explicitly typed a private RFC 1918 LAN HTTPS IP, ask for explicit opt-in.
            val candidateHost = try {
                val withScheme = if (rawInput.contains("://")) rawInput.trim() else "https://${rawInput.trim()}"
                URI(withScheme).host?.lowercase() ?: ""
            } catch (_: Exception) {
                ""
            }
            if (HostAllowlist.isPrivateLanIpv4(candidateHost)) {
                AlertDialog.Builder(this)
                    .setTitle("Trust Private LAN HTTPS Host?")
                    .setMessage("Allow HTTPS connection to private LAN host $candidateHost? TLS certificate validation remains strictly enforced.")
                    .setPositiveButton("Trust & Connect") { _, _ ->
                        store.approveLanHost(candidateHost)
                        attemptConnect(rawInput)
                    }
                    .setNegativeButton("Cancel", null)
                    .show()
                return
            }
            showConnectError(validation.reason)
            return
        }

        activeOriginKey = validation.originKey
        activeStreaming = true
        store.recordConnection(validation.normalizedUrl)
        renderHistory()
        enterViewer(validation.normalizedUrl)
    }

    private fun enterViewer(url: String) {
        homeContainer.visibility = View.GONE
        viewerContainer.visibility = View.VISIBLE
        applyImmersiveMode(true)
        applyKeepScreenOn()
        webView.onResume()
        webView.loadUrl(url)
        webView.requestFocus()
    }

    private fun exitViewer() {
        activeStreaming = false
        webView.evaluateJavascript("window.dispatchEvent(new Event('pagehide'));", null)
        webView.loadUrl("about:blank")
        activeOriginKey = null
        viewerContainer.visibility = View.GONE
        homeContainer.visibility = View.VISIBLE
        applyImmersiveMode(false)
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    private fun applyImmersiveMode(immersive: Boolean) {
        val controller = WindowInsetsControllerCompat(window, window.decorView)
        if (immersive) {
            controller.systemBarsBehavior =
                WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            controller.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            controller.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    private fun applyKeepScreenOn() {
        if (viewerContainer.visibility == View.VISIBLE && store.keepScreenOn) {
            window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        }
    }

    private fun launchExternalTailscaleApp() {
        val pkg = "com.tailscale.ipn"
        val launchIntent = packageManager.getLaunchIntentForPackage(pkg)
        if (launchIntent != null) {
            startActivity(launchIntent)
        } else {
            AlertDialog.Builder(this)
                .setTitle("Tailscale App Required")
                .setMessage("TailRemote_Extend uses the official external Tailscale app rather than embedding a VPN. Install Tailscale from Google Play?")
                .setPositiveButton("Open Play Store") { _, _ ->
                    openExternalBrowser("https://play.google.com/store/apps/details?id=$pkg")
                }
                .setNegativeButton("Cancel", null)
                .show()
        }
    }

    private fun renderHistory() {
        historyContainer.removeAllViews()
        val list = store.getHistory()
        if (list.isEmpty()) {
            val empty = TextView(this).apply {
                text = "No recent hosts yet. Enter your Tailscale MagicDNS URL above."
                setTextColor(0xFF71717A.toInt())
                textSize = 12f
            }
            historyContainer.addView(empty)
            return
        }
        for (item in list) {
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                setPadding(0, 6, 0, 6)
            }
            val connectBtn = Button(this).apply {
                text = item.url
                isAllCaps = false
                textSize = 12f
                setTextColor(0xFFE4E4E7.toInt())
                setBackgroundColor(0xFF27272A.toInt())
                layoutParams = LinearLayout.LayoutParams(0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener {
                    hostUrlInput.setText(item.url)
                    attemptConnect(item.url)
                }
            }
            val delBtn = Button(this).apply {
                text = "×"
                textSize = 13f
                setTextColor(0xFFF87171.toInt())
                setBackgroundColor(0xFF1F1F23.toInt())
                layoutParams = LinearLayout.LayoutParams(96, LinearLayout.LayoutParams.WRAP_CONTENT).apply {
                    marginStart = 8
                }
                setOnClickListener {
                    store.removeHistory(item.url)
                    renderHistory()
                }
            }
            row.addView(connectBtn)
            row.addView(delBtn)
            historyContainer.addView(row)
        }
    }

    private fun syncChannelButtons() {
        val isBeta = store.updateChannel == UpdatePolicy.Channel.BETA
        channelStableButton.setBackgroundColor(if (!isBeta) 0xFF2563EB.toInt() else 0xFF27272A.toInt())
        channelStableButton.setTextColor(0xFFFFFFFF.toInt())
        channelBetaButton.setBackgroundColor(if (isBeta) 0xFF2563EB.toInt() else 0xFF27272A.toInt())
        channelBetaButton.setTextColor(0xFFFFFFFF.toInt())
    }

    private fun runUpdateCheck(manual: Boolean) {
        val channel = store.updateChannel
        updateStatusText.text = "Checking ${channel.wire} channel on ${UpdatePolicy.UPDATE_REPO}…"
        installUpdateButton.visibility = View.GONE

        bgExecutor.execute {
            val result = updater.checkForUpdate(BuildConfig.VERSION_NAME, channel)
            lastUpdateCheck = result
            downloadedUpdateFile = null

            runOnUiThread {
                if (!result.ok) {
                    updateStatusText.text = if (manual) {
                        "Update check failed: ${result.error}"
                    } else {
                        "Current: v${BuildConfig.VERSION_NAME} (${channel.wire})"
                    }
                    return@runOnUiThread
                }
                if (!result.updateAvailable) {
                    updateStatusText.text = "Up to date: v${BuildConfig.VERSION_NAME} (${channel.wire} channel)"
                    return@runOnUiThread
                }
                updateStatusText.text =
                    "Update available: v${result.version} (signature verified ✓)\n${result.notes.take(180)}"
                installUpdateButton.visibility = View.VISIBLE
            }

            if (result.ok && result.updateAvailable && store.autoDownloadUpdates) {
                val dl = updater.downloadAndVerifyApk(result)
                if (dl.ok && dl.apkFile != null) {
                    downloadedUpdateFile = dl.apkFile
                    runOnUiThread {
                        updateStatusText.text =
                            "Ready to install: v${result.version} (ECDSA + SHA-256 verified ✓)"
                    }
                }
            }
        }
    }

    private fun confirmAndInstallUpdate() {
        val info = lastUpdateCheck ?: return
        if (!info.ok || !info.updateAvailable || !info.signatureVerified) return

        val msg = buildString {
            append("Download and open Android installer for TailRemote_Extend v${info.version}?\n")
            append("• Signature verified with pinned ECDSA P-256 key\n")
            append("• SHA-256 verified before launching system installer\n")
            if (activeStreaming) {
                append("• Warning: active remote session will pause during install.")
            }
        }
        AlertDialog.Builder(this)
            .setTitle("Install Verified Update")
            .setMessage(msg)
            .setPositiveButton("Install") { _, _ ->
                installUpdateButton.isEnabled = false
                updateStatusText.text = "Downloading & verifying v${info.version}…"
                bgExecutor.execute {
                    val readyFile = downloadedUpdateFile?.takeIf { it.exists() }
                    val dl = if (readyFile != null) {
                        AppUpdater.DownloadResult(true, readyFile)
                    } else {
                        updater.downloadAndVerifyApk(info) { pct ->
                            runOnUiThread {
                                updateStatusText.text = "Downloading v${info.version}… $pct%"
                            }
                        }
                    }
                    runOnUiThread {
                        installUpdateButton.isEnabled = true
                        if (!dl.ok || dl.apkFile == null) {
                            updateStatusText.text = "Update failed: ${dl.error} (existing version preserved)"
                            return@runOnUiThread
                        }
                        downloadedUpdateFile = dl.apkFile
                        updateStatusText.text = "Verified ✓ Opening Android installer…"
                        startActivity(updater.buildInstallIntent(dl.apkFile))
                    }
                }
            }
            .setNegativeButton("Later", null)
            .show()
    }

    private fun showConnectError(msg: String) {
        connectErrorText.text = msg
        connectErrorText.visibility = View.VISIBLE
    }

    private fun preferHighRefreshDisplayMode() {
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) return
        try {
            val currentDisplay = display ?: return
            val bestMode = currentDisplay.supportedModes
                .filter { it.physicalWidth == currentDisplay.mode.physicalWidth && it.physicalHeight == currentDisplay.mode.physicalHeight }
                .maxByOrNull { it.refreshRate }
            if (bestMode != null && bestMode.refreshRate > currentDisplay.mode.refreshRate) {
                val attrs = window.attributes
                attrs.preferredDisplayModeId = bestMode.modeId
                window.attributes = attrs
            }
        } catch (_: Exception) {
            // Keep default system display mode if device disallows refresh override.
        }
    }

    private fun openExternalBrowser(url: String) {
        try {
            startActivity(Intent(Intent.ACTION_VIEW, Uri.parse(url)))
        } catch (_: Exception) {
            Toast.makeText(this, "No browser available to open link.", Toast.LENGTH_SHORT).show()
        }
    }

    private fun registerNetworkRecovery() {
        val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
        val cb = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                runOnUiThread {
                    if (viewerContainer.visibility == View.VISIBLE) {
                        webView.evaluateJavascript("window.dispatchEvent(new Event('online'));", null)
                    }
                }
            }
        }
        networkCallback = cb
        try {
            cm.registerDefaultNetworkCallback(cb)
        } catch (_: Exception) {
            networkCallback = null
        }
    }

    override fun onResume() {
        super.onResume()
        if (viewerContainer.visibility == View.VISIBLE) {
            applyImmersiveMode(true)
            applyKeepScreenOn()
            webView.onResume()
            webView.evaluateJavascript("window.dispatchEvent(new Event('online'));", null)
        }
    }

    override fun onPause() {
        if (viewerContainer.visibility == View.VISIBLE) {
            webView.onPause()
        }
        super.onPause()
    }

    override fun onDestroy() {
        networkCallback?.let { cb ->
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
            try { cm?.unregisterNetworkCallback(cb) } catch (_: Exception) {}
        }
        bgExecutor.shutdownNow()
        webView.destroy()
        super.onDestroy()
    }

    /**
     * Restricted JS bridge exposed ONLY to the currently validated trusted host origin.
     * Every call verifies the live WebView origin before accessing Android clipboard or settings.
     */
    inner class TrustedJsBridge {
        private fun isAuthorizedOrigin(): Boolean {
            var ok = false
            val latch = java.util.concurrent.CountDownLatch(1)
            runOnUiThread {
                ok = HostAllowlist.isSameTrustedOrigin(webView.url, activeOriginKey)
                latch.countDown()
            }
            latch.await()
            return ok
        }

        @JavascriptInterface
        fun readClipboardText(): String {
            if (!isAuthorizedOrigin()) return ""
            var result = ""
            val latch = java.util.concurrent.CountDownLatch(1)
            runOnUiThread {
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                result = cm?.primaryClip?.getItemAt(0)?.coerceToText(this@MainActivity)?.toString() ?: ""
                latch.countDown()
            }
            latch.await()
            return result
        }

        @JavascriptInterface
        fun writeClipboardText(text: String) {
            if (!isAuthorizedOrigin()) return
            runOnUiThread {
                val cm = getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                cm?.setPrimaryClip(ClipData.newPlainText("TailRemote_Extend", text))
            }
        }

        @JavascriptInterface
        fun isTailscaleInstalled(): Boolean {
            if (!isAuthorizedOrigin()) return false
            return try {
                packageManager.getPackageInfo("com.tailscale.ipn", PackageManager.GET_ACTIVITIES)
                true
            } catch (_: Exception) {
                false
            }
        }

        @JavascriptInterface
        fun getDeviceMemoryJson(): String {
            if (!isAuthorizedOrigin()) return "{}"
            return try {
                val am = getSystemService(Context.ACTIVITY_SERVICE) as? android.app.ActivityManager
                val memInfo = android.app.ActivityManager.MemoryInfo()
                am?.getMemoryInfo(memInfo)
                val dbg = android.os.Debug.MemoryInfo()
                android.os.Debug.getMemoryInfo(dbg)
                val totalPssMb = dbg.totalPss / 1024.0
                val availMb = memInfo.availMem / (1024.0 * 1024.0)
                val lowMem = memInfo.lowMemory
                """{"appTotalPssMB":${"%.1f".format(java.util.Locale.US, totalPssMb)},"availSysMB":${"%.1f".format(java.util.Locale.US, availMb)},"lowMemory":$lowMem}"""
            } catch (_: Exception) {
                "{}"
            }
        }

        @JavascriptInterface
        fun getCodecDiagnosticsJson(): String {
            if (!isAuthorizedOrigin()) return "{}"
            return try {
                val diag = WebRtcCodecDiagnostics.inspect()
                """{"h264HwDecoders":${diag.h264HardwareDecoders},"hevcHwDecoders":${diag.hevcHardwareDecoders},"maxConcurrentH264":${diag.maxConcurrentH264},"maxConcurrentHevc":${diag.maxConcurrentHevc},"dual1080p60Ready":${diag.dual1080p60LikelyHardware}}"""
            } catch (_: Exception) {
                "{}"
            }
        }
    }
}
