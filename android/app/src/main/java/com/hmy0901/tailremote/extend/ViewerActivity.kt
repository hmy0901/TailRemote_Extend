package com.hmy0901.tailremote.extend

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.net.ConnectivityManager
import android.net.Network
import android.os.Build
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.text.Editable
import android.text.TextWatcher
import android.view.Gravity
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.view.inputmethod.InputMethodManager
import android.widget.Button
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import org.webrtc.EglBase
import java.util.Locale
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicInteger

/**
 * Pure native Android remote desktop viewer activity.
 * Features:
 *  - Native libwebrtc (MediaCodec HW H.265/H.264 + Opus audio + SCTP DataChannels)
 *  - Shared-EglBase OpenGL ES 3.0 multi-display GPU compositor (32:9, vertical, actual, custom)
 *  - 25-400% GPU zoom/pan without altering Windows display settings
 *  - Instant RDP (absolute) <-> TeamViewer (relative, zero-jump) touch mode switching
 *  - S Pen hover/barrel, physical mouse/keyboard, and Samsung DeX freeform resizing
 *  - Collapsible/dockable bilingual floating toolbar exposing all core features
 */
class ViewerActivity : AppCompatActivity() {

    companion object {
        const val EXTRA_ORIGIN_KEY = "origin_key"
        const val EXTRA_DIRECT_COOKIE = "direct_cookie"
        const val EXTRA_HOST_NAME = "host_name"
    }

    private lateinit var store: ConnectionStore
    private lateinit var eglBase: EglBase
    private lateinit var glView: MultiDisplayGlView
    private lateinit var imeBridge: EditText
    private lateinit var diagHud: TextView
    private lateinit var toolbarContainer: HorizontalScrollView
    private lateinit var toolbarRow: LinearLayout
    private lateinit var toolbarExpandPill: Button
    private lateinit var shortcutBarContainer: HorizontalScrollView
    private lateinit var shortcutBarRow: LinearLayout

    private lateinit var apiClient: HostApiClient
    private lateinit var sessionManager: NativeSessionManager
    private val inputCtrl = NativeInputController()
    private val uiHandler = Handler(Looper.getMainLooper())
    private val bg = Executors.newSingleThreadExecutor()
    private val ptrSeq = AtomicInteger(1)

    private var viewMode = WorkspaceLayoutEngine.ViewMode.ALL
    private var arrangement = WorkspaceLayoutEngine.Arrangement.HORIZONTAL
    private var zoomMode = WorkspaceLayoutEngine.ZoomMode.FIT
    private var zoom = 1.0f
    private var panX = 0f
    private var panY = 0f
    private var singleDisplayIdx = 0
    private var showHud = true
    private var fullscreen = true
    private var keyboardOpen = false
    private var lastMouseButtons = 0
    private var mouseDragOriginDisplay = ""
    private var networkCallback: ConnectivityManager.NetworkCallback? = null

    private var wsLayout = WorkspaceLayoutEngine.WorkspaceLayout()
    private val longPressTick = object : Runnable {
        override fun run() {
            dispatchActions(inputCtrl.tickTimers(wsLayout, System.currentTimeMillis()))
            uiHandler.postDelayed(this, 60L)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(R.layout.activity_viewer)

        store = ConnectionStore(this)
        val originKey = intent.getStringExtra(EXTRA_ORIGIN_KEY) ?: run { finish(); return }
        apiClient = HostApiClient(originKey).apply {
            directCookie = intent.getStringExtra(EXTRA_DIRECT_COOKIE) ?: ""
        }

        inputCtrl.settings.mode = when (store.touchMode) {
            "teamviewer" -> NativeInputController.OpMode.TEAMVIEWER_TOUCH
            "desktop" -> NativeInputController.OpMode.DESKTOP_NATIVE
            else -> NativeInputController.OpMode.RDP_TOUCH
        }
        inputCtrl.settings.teamViewerSensitivity = store.teamViewerSensitivity
        inputCtrl.settings.teamViewerAccel = store.teamViewerAccel
        inputCtrl.settings.followCursor = store.followCursor

        glView = findViewById(R.id.glCompositor)
        imeBridge = findViewById(R.id.imeInputBridge)
        diagHud = findViewById(R.id.diagHud)
        toolbarContainer = findViewById(R.id.floatingToolbarContainer)
        toolbarRow = findViewById(R.id.floatingToolbarRow)
        toolbarExpandPill = findViewById(R.id.toolbarExpandPill)
        shortcutBarContainer = findViewById(R.id.shortcutBarContainer)
        shortcutBarRow = findViewById(R.id.shortcutBarRow)

        eglBase = EglBase.create()
        glView.initWithSharedEgl(eglBase.eglBaseContext)

        sessionManager = NativeSessionManager(
            context = this,
            eglBase = eglBase,
            apiClient = apiClient,
            store = store,
            onVideoFrame = { displayId, frame -> glView.pushVideoFrame(displayId, frame) },
            onStateChanged = { status, count ->
                runOnUiThread {
                    if (count == 0 && status != "Connected") {
                        diagHud.text = "Status: $status"
                    }
                }
            },
            onDiagnosticsUpdated = { diag ->
                runOnUiThread { updateDiagHud(diag) }
            }
        )
        sessionManager.renderFpsProvider = { glView.renderedFps }
        glView.cursorOverlayProvider = {
            val cur = sessionManager.cursorController.snapshot
            when {
                cur.valid && cur.visible && cur.insideDisplay && !cur.embeddedInVideo &&
                    inputCtrl.settings.mode != NativeInputController.OpMode.DESKTOP_NATIVE -> {
                    val pt = WorkspaceLayoutEngine.displayToViewport(wsLayout, cur.displayId, cur.u, cur.v)
                    if (pt.valid) MultiDisplayGlView.CursorDrawState(pt.x, pt.y, cur.hotX.toFloat(), cur.hotY.toFloat(), cur.shape) else null
                }
                inputCtrl.settings.mode == NativeInputController.OpMode.TEAMVIEWER_TOUCH && inputCtrl.cursorInitialized -> {
                    MultiDisplayGlView.CursorDrawState(inputCtrl.cursorVx, inputCtrl.cursorVy, 0f, 0f, "default")
                }
                else -> null
            }
        }

        preferHighRefreshDisplayMode()
        applyImmersiveMode(true)
        if (store.keepScreenOn) window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        toolbarExpandPill.setOnClickListener {
            toolbarExpandPill.visibility = View.GONE
            toolbarContainer.visibility = View.VISIBLE
        }
        applyToolbarDock()
        rebuildToolbar()
        rebuildShortcutBar()
        bindInputListeners()
        registerNetworkRecovery()

        glView.post {
            rebuildWorkspace()
            connectInitialStreams()
        }
        uiHandler.postDelayed(longPressTick, 100L)
    }

    private fun isZh(): Boolean = store.language != "en"

    private fun connectInitialStreams() {
        diagHud.text = if (isZh()) "連線中…" else "Connecting…"
        bg.execute {
            val status = apiClient.fetchStatus()
            if (!status.ok) {
                runOnUiThread { diagHud.text = "Error: ${status.error}" }
                return@execute
            }
            var displays = status.displays
            if (store.autoExtendOnConnect && status.vddInstalled) {
                val ext = apiClient.createOrReuseVirtualDisplay(store.clientId, 1920, 1080)
                if (ext.ok) {
                    val refreshed = apiClient.fetchStatus()
                    if (refreshed.ok) displays = refreshed.displays
                }
            }
            sessionManager.displays = displays
            val visible = WorkspaceLayoutEngine.selectVisibleIndices(displays, viewMode)
            sessionManager.startForDisplays(displays, visible) { ok, err ->
                runOnUiThread {
                    rebuildWorkspace()
                    rebuildToolbar()
                    if (!ok) {
                        Toast.makeText(this, "Stream failed: $err", Toast.LENGTH_LONG).show()
                        diagHud.text = "Error: $err"
                    }
                }
            }
        }
    }

    private fun rebuildWorkspace() {
        val w = glView.width.toFloat().coerceAtLeast(1f)
        val h = glView.height.toFloat().coerceAtLeast(1f)
        val displays = sessionManager.displays
        val singleId = if (viewMode == WorkspaceLayoutEngine.ViewMode.SINGLE && displays.isNotEmpty()) {
            displays[singleDisplayIdx % displays.size].id
        } else ""
        wsLayout = WorkspaceLayoutEngine.computeLayout(
            displays, viewMode, arrangement, w, h, zoomMode, zoom, panX, panY,
            singleDisplayId = singleId
        )
        zoom = wsLayout.effectiveScale
        panX = wsLayout.panX
        panY = wsLayout.panY
        glView.workspaceLayout = wsLayout
    }

    private fun applyToolbarDock() {
        val bottom = store.toolbarDock == "bottom"
        (toolbarContainer.layoutParams as FrameLayout.LayoutParams).apply {
            gravity = (if (bottom) Gravity.BOTTOM else Gravity.TOP) or Gravity.CENTER_HORIZONTAL
            topMargin = if (bottom) 0 else 10
            bottomMargin = if (bottom) 12 else 0
        }
        (toolbarExpandPill.layoutParams as FrameLayout.LayoutParams).apply {
            gravity = (if (bottom) Gravity.BOTTOM else Gravity.TOP) or Gravity.CENTER_HORIZONTAL
            topMargin = if (bottom) 0 else 10
            bottomMargin = if (bottom) 12 else 0
        }
        (diagHud.layoutParams as FrameLayout.LayoutParams).apply {
            gravity = (if (bottom) Gravity.TOP else Gravity.TOP) or Gravity.START
            topMargin = if (bottom) 12 else 110
        }
        toolbarContainer.requestLayout()
        toolbarExpandPill.requestLayout()
        diagHud.requestLayout()
    }

    private fun chip(label: String, active: Boolean = false, danger: Boolean = false, onClick: () -> Unit): Button {
        val padH = (10 * resources.displayMetrics.density).toInt()
        return Button(this).apply {
            text = label
            isAllCaps = false
            textSize = 11.5f
            setPadding(padH, 0, padH, 0)
            minWidth = 0
            minimumWidth = 0
            setTextColor(Color.WHITE)
            setBackgroundColor(
                when {
                    danger -> 0xFFB91C1C.toInt()
                    active -> 0xFF2563EB.toInt()
                    else -> 0xFF232936.toInt()
                }
            )
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.WRAP_CONTENT,
                (34 * resources.displayMetrics.density).toInt()
            ).apply { marginEnd = 6 }
            setOnClickListener { onClick() }
        }
    }

    private fun rebuildToolbar() {
        toolbarRow.removeAllViews()
        val zh = isZh()

        // Collapse button
        toolbarRow.addView(chip("▴") {
            toolbarContainer.visibility = View.GONE
            toolbarExpandPill.text = if (zh) "≡ 工具列" else "≡ Toolbar"
            toolbarExpandPill.visibility = View.VISIBLE
        })

        // Display mode controls
        toolbarRow.addView(chip(if (zh) "主螢幕" else "Pri", viewMode == WorkspaceLayoutEngine.ViewMode.PRIMARY) {
            viewMode = WorkspaceLayoutEngine.ViewMode.PRIMARY; onDisplayModeChanged()
        })
        toolbarRow.addView(chip(if (zh) "延伸" else "Ext", viewMode == WorkspaceLayoutEngine.ViewMode.EXTENDED) {
            viewMode = WorkspaceLayoutEngine.ViewMode.EXTENDED; onDisplayModeChanged()
        })
        toolbarRow.addView(chip(if (zh) "指定" else "One", viewMode == WorkspaceLayoutEngine.ViewMode.SINGLE) {
            val list = sessionManager.displays
            if (list.isNotEmpty()) {
                singleDisplayIdx = if (viewMode == WorkspaceLayoutEngine.ViewMode.SINGLE) (singleDisplayIdx + 1) % list.size else 0
                viewMode = WorkspaceLayoutEngine.ViewMode.SINGLE
                onDisplayModeChanged()
            }
        })
        toolbarRow.addView(chip(if (zh) "全部" else "All", viewMode == WorkspaceLayoutEngine.ViewMode.ALL) {
            viewMode = WorkspaceLayoutEngine.ViewMode.ALL; onDisplayModeChanged()
        })
        toolbarRow.addView(chip("+VDD") {
            sessionManager.addVirtualDisplay { ok, err ->
                runOnUiThread {
                    if (ok) { viewMode = WorkspaceLayoutEngine.ViewMode.ALL; onDisplayModeChanged() }
                    else Toast.makeText(this, err, Toast.LENGTH_SHORT).show()
                }
            }
        })

        // RDP / TeamViewer / Desktop operation modes (1-tap prominent!)
        toolbarRow.addView(chip("RDP", inputCtrl.settings.mode == NativeInputController.OpMode.RDP_TOUCH) {
            inputCtrl.settings.mode = NativeInputController.OpMode.RDP_TOUCH
            store.touchMode = "rdp"; rebuildToolbar()
        })
        toolbarRow.addView(chip("TeamViewer", inputCtrl.settings.mode == NativeInputController.OpMode.TEAMVIEWER_TOUCH) {
            inputCtrl.settings.mode = NativeInputController.OpMode.TEAMVIEWER_TOUCH
            store.touchMode = "teamviewer"; rebuildToolbar()
        })

        // Multi-display arrangement
        toolbarRow.addView(chip("32:9", arrangement == WorkspaceLayoutEngine.Arrangement.HORIZONTAL) {
            arrangement = WorkspaceLayoutEngine.Arrangement.HORIZONTAL; rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "垂直" else "Vert", arrangement == WorkspaceLayoutEngine.Arrangement.VERTICAL) {
            arrangement = WorkspaceLayoutEngine.Arrangement.VERTICAL; rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "拓撲" else "Topo", arrangement == WorkspaceLayoutEngine.Arrangement.ACTUAL) {
            arrangement = WorkspaceLayoutEngine.Arrangement.ACTUAL; rebuildWorkspace(); rebuildToolbar()
        })

        // Zoom 25%-400% + Fit + 1:1 + Pan Lock
        toolbarRow.addView(chip("−") {
            zoomMode = WorkspaceLayoutEngine.ZoomMode.FREE
            zoom = WorkspaceLayoutEngine.clampZoom(zoom * 0.85f)
            rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip("${(zoom * 100).toInt()}%") {
            zoomMode = WorkspaceLayoutEngine.ZoomMode.FIT; rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip("+") {
            zoomMode = WorkspaceLayoutEngine.ZoomMode.FREE
            zoom = WorkspaceLayoutEngine.clampZoom(zoom * 1.15f)
            rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "適應" else "Fit", zoomMode == WorkspaceLayoutEngine.ZoomMode.FIT) {
            zoomMode = WorkspaceLayoutEngine.ZoomMode.FIT; rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip("1:1", zoomMode == WorkspaceLayoutEngine.ZoomMode.ACTUAL_1TO1) {
            zoomMode = WorkspaceLayoutEngine.ZoomMode.ACTUAL_1TO1; rebuildWorkspace(); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "平移" else "Pan", inputCtrl.settings.panLock) {
            inputCtrl.settings.panLock = !inputCtrl.settings.panLock; rebuildToolbar()
        })

        // Performance & Codec
        val fpsLbl = if (store.preferredFps == 0) "Auto" else "${store.preferredFps}FPS"
        toolbarRow.addView(chip(fpsLbl) {
            val cycle = listOf(0, 30, 60, 90, 120)
            store.preferredFps = cycle[(cycle.indexOf(store.preferredFps) + 1) % cycle.size]
            sessionManager.applyStreamSettings(store.preferredFps, store.perfProfile)
            rebuildToolbar()
        })
        val profLbl = when (store.perfProfile) {
            "low-latency" -> if (zh) "低延遲" else "LowL"
            "quality" -> if (zh) "畫質" else "HQ"
            else -> if (zh) "平衡" else "Bal"
        }
        toolbarRow.addView(chip(profLbl) {
            store.perfProfile = when (store.perfProfile) {
                "low-latency" -> "balanced"
                "balanced" -> "quality"
                else -> "low-latency"
            }
            sessionManager.applyStreamSettings(store.preferredFps, store.perfProfile)
            rebuildToolbar()
        })
        toolbarRow.addView(chip("HUD", showHud) {
            showHud = !showHud
            diagHud.visibility = if (showHud) View.VISIBLE else View.GONE
            rebuildToolbar()
        })

        // Keyboard, dock, fullscreen, disconnect
        toolbarRow.addView(chip(if (zh) "鍵盤" else "Keys", keyboardOpen) { toggleSoftKeyboard() })
        toolbarRow.addView(chip(if (store.toolbarDock == "bottom") "↑" else "↓") {
            store.toolbarDock = if (store.toolbarDock == "bottom") "top" else "bottom"
            applyToolbarDock(); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "全螢幕" else "Full", fullscreen) {
            fullscreen = !fullscreen; applyImmersiveMode(fullscreen); rebuildToolbar()
        })
        toolbarRow.addView(chip(if (zh) "斷線" else "Exit", danger = true) {
            sessionManager.disconnectAll()
            finish()
        })
    }

    private fun rebuildShortcutBar() {
        shortcutBarRow.removeAllViews()
        val shortcuts = listOf(
            "Esc" to "Escape",
            "Tab" to "Tab",
            "Win" to "MetaLeft",
            "Enter" to "Enter",
            "Del" to "Delete",
            "←" to "ArrowLeft",
            "↑" to "ArrowUp",
            "↓" to "ArrowDown",
            "→" to "ArrowRight"
        )
        for ((lbl, domCode) in shortcuts) {
            shortcutBarRow.addView(chip(lbl) {
                sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(true, 0, false, domCode))
                sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(false, 0, false, domCode))
            })
        }
        shortcutBarRow.addView(chip("Alt+Tab") {
            sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(true, 0x04, false, "AltLeft"))
            sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(true, 0x04, false, "Tab"))
            sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(false, 0x04, false, "Tab"))
            sessionManager.sendBinaryAll("input", NativeInputController.Wire.key(false, 0, false, "AltLeft"))
        })
        shortcutBarRow.addView(chip("Ctrl+Alt+Del (SAS)") {
            sessionManager.sendTextAll("sas")
        })
        shortcutBarRow.addView(chip(if (isZh()) "同步剪貼簿" else "Paste Clip") {
            bg.execute {
                val remote = apiClient.getClipboard() ?: return@execute
                runOnUiThread {
                    val cm = getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                    cm?.setPrimaryClip(ClipData.newPlainText("TailRemote_Extend", remote))
                    Toast.makeText(this, "Clipboard synced", Toast.LENGTH_SHORT).show()
                }
            }
        })
    }

    private fun onDisplayModeChanged() {
        rebuildWorkspace()
        val displays = sessionManager.displays
        val singleId = if (viewMode == WorkspaceLayoutEngine.ViewMode.SINGLE && displays.isNotEmpty()) {
            displays[singleDisplayIdx % displays.size].id
        } else ""
        val visible = WorkspaceLayoutEngine.selectVisibleIndices(displays, viewMode, singleId)
        sessionManager.syncVisibleDisplays(displays, visible)
        rebuildToolbar()
    }

    private fun toggleSoftKeyboard() {
        keyboardOpen = !keyboardOpen
        shortcutBarContainer.visibility = if (keyboardOpen) View.VISIBLE else View.GONE
        val imm = getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        if (keyboardOpen) {
            imeBridge.requestFocus()
            imm?.showSoftInput(imeBridge, InputMethodManager.SHOW_IMPLICIT)
        } else {
            imm?.hideSoftInputFromWindow(imeBridge.windowToken, 0)
            glView.requestFocus()
        }
        rebuildToolbar()
    }

    private fun bindInputListeners() {
        imeBridge.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, start: Int, count: Int, after: Int) = Unit
            override fun onTextChanged(s: CharSequence?, start: Int, before: Int, count: Int) = Unit
            override fun afterTextChanged(s: Editable?) {
                val text = s?.toString() ?: return
                if (text.isNotEmpty()) {
                    sessionManager.sendBinaryAll("input", NativeInputController.Wire.text(text))
                    s.clear()
                }
            }
        })

        // Physical mouse, touchpad, and S Pen hover/wheel/button passthrough
        glView.setOnGenericMotionListener { _, event ->
            val isMouse = event.isFromSource(InputDevice.SOURCE_MOUSE) || event.isFromSource(InputDevice.SOURCE_TOUCHPAD)
            val isStylus = event.isFromSource(InputDevice.SOURCE_STYLUS)
            if (isMouse || isStylus) {
                val hit = WorkspaceLayoutEngine.viewportToDisplay(wsLayout, event.x, event.y)
                if (hit.found) {
                    when (event.actionMasked) {
                        MotionEvent.ACTION_HOVER_MOVE -> {
                            sessionManager.sendBinary(
                                hit.displayId, "mouse",
                                NativeInputController.Wire.mouseMove(0, hit.u, hit.v, ptrSeq.getAndIncrement())
                            )
                            return@setOnGenericMotionListener true
                        }
                        MotionEvent.ACTION_SCROLL -> {
                            val dy = -event.getAxisValue(MotionEvent.AXIS_VSCROLL) * 120f
                            val dx = event.getAxisValue(MotionEvent.AXIS_HSCROLL) * 120f
                            sessionManager.sendBinary(
                                hit.displayId, "input",
                                NativeInputController.Wire.wheel(0, true, hit.u, hit.v, dx, dy)
                            )
                            return@setOnGenericMotionListener true
                        }
                    }
                }
            }
            false
        }

        glView.setOnTouchListener { _, event ->
            val toolType = event.getToolType(0)
            val isMouse = event.isFromSource(InputDevice.SOURCE_MOUSE) || toolType == MotionEvent.TOOL_TYPE_MOUSE
            val isStylus = toolType == MotionEvent.TOOL_TYPE_STYLUS

            if (isMouse) {
                handlePhysicalMouse(event)
                return@setOnTouchListener true
            }
            if (isStylus) {
                handleStylus(event)
                return@setOnTouchListener true
            }

            val now = System.currentTimeMillis()
            val idx = event.actionIndex
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN, MotionEvent.ACTION_POINTER_DOWN -> {
                    val pt = NativeInputController.TouchPoint(event.getPointerId(idx), event.getX(idx), event.getY(idx))
                    dispatchActions(inputCtrl.onDown(wsLayout, glView.width.toFloat(), glView.height.toFloat(), pt, now))
                }
                MotionEvent.ACTION_MOVE -> {
                    val pts = (0 until event.pointerCount).map {
                        NativeInputController.TouchPoint(event.getPointerId(it), event.getX(it), event.getY(it))
                    }
                    dispatchActions(inputCtrl.onMove(wsLayout, glView.width.toFloat(), glView.height.toFloat(), pts))
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_POINTER_UP -> {
                    val pt = NativeInputController.TouchPoint(event.getPointerId(idx), event.getX(idx), event.getY(idx))
                    dispatchActions(inputCtrl.onUp(wsLayout, pt, now))
                }
                MotionEvent.ACTION_CANCEL -> dispatchActions(inputCtrl.releaseAll())
            }
            true
        }
    }

    private fun handlePhysicalMouse(event: MotionEvent) {
        val hit = WorkspaceLayoutEngine.viewportToDisplay(wsLayout, event.x, event.y)
        val curButtons = event.buttonState
        val btnMap = listOf(
            MotionEvent.BUTTON_PRIMARY to 0,
            MotionEvent.BUTTON_TERTIARY to 1,
            MotionEvent.BUTTON_SECONDARY to 2,
            MotionEvent.BUTTON_BACK to 3,
            MotionEvent.BUTTON_FORWARD to 4
        )
        for ((mask, code) in btnMap) {
            val wasDown = (lastMouseButtons and mask) != 0
            val nowDown = (curButtons and mask) != 0
            if (nowDown && !wasDown && hit.found) {
                mouseDragOriginDisplay = hit.displayId
                sessionManager.sendBinary(hit.displayId, "input",
                    NativeInputController.Wire.mouseButton(true, 0, code, hit.u, hit.v, ptrSeq.getAndIncrement()))
            } else if (!nowDown && wasDown) {
                if (hit.found && mouseDragOriginDisplay.isNotEmpty() && hit.displayId != mouseDragOriginDisplay) {
                    sessionManager.sendBinary(mouseDragOriginDisplay, "input",
                        NativeInputController.Wire.buttonUpNoWarp(0, code))
                } else if (hit.found) {
                    sessionManager.sendBinary(hit.displayId, "input",
                        NativeInputController.Wire.mouseButton(false, 0, code, hit.u, hit.v, ptrSeq.getAndIncrement()))
                }
            }
        }
        lastMouseButtons = curButtons
        if (event.actionMasked == MotionEvent.ACTION_MOVE && hit.found) {
            sessionManager.sendBinary(hit.displayId, "mouse",
                NativeInputController.Wire.mouseMove(0, hit.u, hit.v, ptrSeq.getAndIncrement()))
        }
    }

    private fun handleStylus(event: MotionEvent) {
        val hit = WorkspaceLayoutEngine.viewportToDisplay(wsLayout, event.x, event.y)
        if (!hit.found) return
        val barrel = (event.buttonState and MotionEvent.BUTTON_STYLUS_PRIMARY) != 0
        val btn = if (barrel) 2 else 0
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN ->
                sessionManager.sendBinary(hit.displayId, "input",
                    NativeInputController.Wire.mouseButton(true, 0, btn, hit.u, hit.v, ptrSeq.getAndIncrement()))
            MotionEvent.ACTION_MOVE ->
                sessionManager.sendBinary(hit.displayId, "mouse",
                    NativeInputController.Wire.mouseMove(0, hit.u, hit.v, ptrSeq.getAndIncrement()))
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL ->
                sessionManager.sendBinary(hit.displayId, "input",
                    NativeInputController.Wire.mouseButton(false, 0, btn, hit.u, hit.v, ptrSeq.getAndIncrement()))
        }
    }

    private fun dispatchActions(actions: List<NativeInputController.Action>) {
        for (a in actions) {
            when (a) {
                is NativeInputController.Action.Move ->
                    sessionManager.sendBinary(a.displayId, "mouse",
                        NativeInputController.Wire.mouseMove(0, a.u, a.v, ptrSeq.getAndIncrement()))
                is NativeInputController.Action.ButtonDown ->
                    sessionManager.sendBinary(a.displayId, "input",
                        NativeInputController.Wire.mouseButton(true, 0, a.button, a.u, a.v, ptrSeq.getAndIncrement()))
                is NativeInputController.Action.ButtonUp ->
                    sessionManager.sendBinary(a.displayId, "input",
                        NativeInputController.Wire.mouseButton(false, 0, a.button, a.u, a.v, ptrSeq.getAndIncrement()))
                is NativeInputController.Action.ButtonUpNoWarp ->
                    sessionManager.sendBinary(a.displayId, "input",
                        NativeInputController.Wire.buttonUpNoWarp(0, a.button))
                is NativeInputController.Action.Wheel ->
                    sessionManager.sendBinary(a.displayId, "input",
                        NativeInputController.Wire.wheel(0, true, a.u, a.v, a.dx, a.dy))
                is NativeInputController.Action.ZoomAt -> {
                    val res = WorkspaceLayoutEngine.zoomAtPoint(
                        wsLayout, glView.width.toFloat(), glView.height.toFloat(),
                        zoom, zoom * a.factor, a.anchorX, a.anchorY, panX, panY
                    )
                    zoomMode = WorkspaceLayoutEngine.ZoomMode.FREE
                    zoom = res.zoom; panX = res.panX; panY = res.panY
                    rebuildWorkspace()
                }
                is NativeInputController.Action.PanBy -> {
                    panX += a.dx; panY += a.dy
                    if (zoomMode == WorkspaceLayoutEngine.ZoomMode.FIT) zoomMode = WorkspaceLayoutEngine.ZoomMode.FREE
                    rebuildWorkspace()
                }
                is NativeInputController.Action.FollowCursor -> {
                    val (npx, npy) = WorkspaceLayoutEngine.followCursorPan(
                        wsLayout, glView.width.toFloat(), glView.height.toFloat(),
                        a.cursorVx, a.cursorVy, 80f, panX, panY
                    )
                    panX = npx; panY = npy
                    rebuildWorkspace()
                }
            }
        }
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        if (event.keyCode == KeyEvent.KEYCODE_BACK && event.action == KeyEvent.ACTION_UP) {
            sessionManager.disconnectAll()
            finish()
            return true
        }
        val dom = AndroidKeyMapper.toDomCode(event.keyCode)
        if (dom != null && (event.action == KeyEvent.ACTION_DOWN || event.action == KeyEvent.ACTION_UP)) {
            val down = event.action == KeyEvent.ACTION_DOWN
            sessionManager.sendBinaryAll(
                "input",
                NativeInputController.Wire.key(down, AndroidKeyMapper.modifiersMask(event), event.repeatCount > 0, dom)
            )
            return true
        }
        return super.dispatchKeyEvent(event)
    }

    private fun updateDiagHud(d: NativeSessionManager.DiagnosticsSnapshot) {
        if (!showHud) return
        diagHud.text = String.format(
            Locale.US,
            "%s | %s (HW) | %d str\nCap %.0f | Enc %.0f | Dec %.0f | Ren %.0f FPS\nRTT: %.1f ms | Est E2E: %.1f ms\n%.1f Mbps | Drop %d | PSS %.0f MB",
            d.networkPath, d.videoCodec, d.activeStreams,
            d.captureFps, d.encodeFps, d.decodeFps, d.renderFps,
            d.rttMs, d.estE2eMs, d.bitrateMbps, d.staleDrops, d.appPssMb
        )
    }

    private fun applyImmersiveMode(immersive: Boolean) {
        val c = WindowInsetsControllerCompat(window, window.decorView)
        if (immersive) {
            c.systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            c.hide(WindowInsetsCompat.Type.systemBars())
        } else {
            c.show(WindowInsetsCompat.Type.systemBars())
        }
    }

    private fun preferHighRefreshDisplayMode() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.R) return
        try {
            val d = display ?: return
            val best = d.supportedModes
                .filter { it.physicalWidth == d.mode.physicalWidth && it.physicalHeight == d.mode.physicalHeight }
                .maxByOrNull { it.refreshRate }
            if (best != null && best.refreshRate > d.mode.refreshRate) {
                window.attributes = window.attributes.apply { preferredDisplayModeId = best.modeId }
            }
        } catch (_: Exception) {}
    }

    private fun registerNetworkRecovery() {
        val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager ?: return
        val cb = object : ConnectivityManager.NetworkCallback() {
            override fun onAvailable(network: Network) {
                if (store.autoReconnect) {
                    runOnUiThread { onDisplayModeChanged() }
                }
            }
        }
        networkCallback = cb
        try { cm.registerDefaultNetworkCallback(cb) } catch (_: Exception) { networkCallback = null }
    }

    override fun onPause() {
        sessionManager.releaseAllInputs()
        super.onPause()
    }

    override fun onDestroy() {
        uiHandler.removeCallbacks(longPressTick)
        networkCallback?.let { cb ->
            val cm = getSystemService(Context.CONNECTIVITY_SERVICE) as? ConnectivityManager
            try { cm?.unregisterNetworkCallback(cb) } catch (_: Exception) {}
        }
        sessionManager.dispose()
        glView.release()
        eglBase.release()
        bg.shutdownNow()
        super.onDestroy()
    }
}
