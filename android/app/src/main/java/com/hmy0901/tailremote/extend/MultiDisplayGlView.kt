package com.hmy0901.tailremote.extend

import android.content.Context
import android.opengl.GLES20
import android.os.Handler
import android.os.HandlerThread
import android.os.SystemClock
import android.util.AttributeSet
import android.view.Choreographer
import android.view.SurfaceHolder
import android.view.SurfaceView
import org.webrtc.EglBase
import org.webrtc.GlRectDrawer
import org.webrtc.VideoFrame
import org.webrtc.VideoFrameDrawer
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.FloatBuffer
import java.util.concurrent.ConcurrentHashMap

/**
 * Native SurfaceView + dedicated shared-EglBase GPU multi-display compositor synced to Choreographer.
 * Renders hardware MediaCodec TextureBuffer (OES) and I420 frames directly into WorkspaceLayoutEngine
 * tile quads in a single GPU pass (zero CPU frame copy!) with 25%-400% zoom/pan and 120Hz cursor overlay.
 */
class MultiDisplayGlView @JvmOverloads constructor(
    context: Context,
    attrs: AttributeSet? = null
) : SurfaceView(context, attrs), SurfaceHolder.Callback, Choreographer.FrameCallback {

    private var sharedEglContext: EglBase.Context? = null
    private var eglBase: EglBase? = null
    private var renderThread: HandlerThread? = null
    private var renderHandler: Handler? = null
    private var videoDrawer: VideoFrameDrawer? = null
    private var rectDrawer: GlRectDrawer? = null
    private var surfaceReady = false
    private var viewW = 1
    private var viewH = 1

    private val latestFrames = ConcurrentHashMap<String, VideoFrame>()
    @Volatile
    var workspaceLayout: WorkspaceLayoutEngine.WorkspaceLayout = WorkspaceLayoutEngine.WorkspaceLayout()
    @Volatile
    var cursorOverlayProvider: (() -> CursorDrawState?)? = null

    data class CursorDrawState(val x: Float, val y: Float, val hotX: Float, val hotY: Float, val shape: String)

    private var fpsStartMs = SystemClock.elapsedRealtime()
    private var fpsFrames = 0
    @Volatile
    var renderedFps: Double = 0.0
        private set

    private var cursorProgram = 0
    private var cursorPosAttr = 0
    private var cursorColorUniform = 0
    private val cursorBuf: FloatBuffer = ByteBuffer.allocateDirect(16 * 4)
        .order(ByteOrder.nativeOrder()).asFloatBuffer()

    init {
        holder.addCallback(this)
    }

    fun initWithSharedEgl(eglContext: EglBase.Context) {
        sharedEglContext = eglContext
        startThreadIfNeeded()
    }

    fun pushVideoFrame(displayId: String, frame: VideoFrame) {
        frame.retain()
        val prev = latestFrames.put(displayId, frame)
        prev?.release()
    }

    private fun startThreadIfNeeded() {
        if (renderThread != null) return
        val t = HandlerThread("TailRemoteGlCompositor", android.os.Process.THREAD_PRIORITY_DISPLAY)
        t.start()
        renderThread = t
        renderHandler = Handler(t.looper)
    }

    override fun surfaceCreated(holder: SurfaceHolder) {
        startThreadIfNeeded()
        renderHandler?.post {
            val ctx = sharedEglContext ?: return@post
            try {
                eglBase?.release()
                val base = EglBase.create(ctx, EglBase.CONFIG_PLAIN)
                base.createSurface(holder.surface)
                base.makeCurrent()
                eglBase = base
                videoDrawer = VideoFrameDrawer()
                rectDrawer = GlRectDrawer()
                initCursorShader()
                surfaceReady = true
            } catch (_: Exception) {
                surfaceReady = false
            }
        }
        Choreographer.getInstance().postFrameCallback(this)
    }

    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
        viewW = width.coerceAtLeast(1)
        viewH = height.coerceAtLeast(1)
    }

    override fun surfaceDestroyed(holder: SurfaceHolder) {
        Choreographer.getInstance().removeFrameCallback(this)
        surfaceReady = false
        renderHandler?.post {
            if (cursorProgram != 0) {
                GLES20.glDeleteProgram(cursorProgram)
                cursorProgram = 0
            }
            videoDrawer?.release()
            videoDrawer = null
            rectDrawer?.release()
            rectDrawer = null
            eglBase?.release()
            eglBase = null
        }
        latestFrames.values.forEach { it.release() }
        latestFrames.clear()
    }

    override fun doFrame(frameTimeNanos: Long) {
        if (!surfaceReady) return
        renderHandler?.post { drawNow() }
        Choreographer.getInstance().postFrameCallback(this)
    }

    private fun drawNow() {
        val base = eglBase ?: return
        val vd = videoDrawer ?: return
        val rd = rectDrawer ?: return
        if (!surfaceReady) return
        try {
            base.makeCurrent()
            GLES20.glViewport(0, 0, viewW, viewH)
            GLES20.glClearColor(0.039f, 0.043f, 0.055f, 1.0f)
            GLES20.glClear(GLES20.GL_COLOR_BUFFER_BIT)

            val ws = workspaceLayout
            for (tile in ws.tiles) {
                val frame = latestFrames[tile.displayId] ?: continue
                val vx = tile.viewportRect.x.toInt()
                val vy = (viewH - tile.viewportRect.bottom).toInt()
                val vw = tile.viewportRect.w.toInt().coerceAtLeast(1)
                val vh = tile.viewportRect.h.toInt().coerceAtLeast(1)
                val drawMatrix = android.graphics.Matrix()
                if (tile.rotation != 0) {
                    drawMatrix.preTranslate(0.5f, 0.5f)
                    drawMatrix.preRotate(tile.rotation.toFloat())
                    drawMatrix.preTranslate(-0.5f, -0.5f)
                }
                vd.drawFrame(frame, rd, drawMatrix, vx, vy, vw, vh)
            }

            cursorOverlayProvider?.invoke()?.let { cur ->
                drawCursorOverlay(cur)
            }

            base.swapBuffers()

            fpsFrames++
            val now = SystemClock.elapsedRealtime()
            val dt = now - fpsStartMs
            if (dt >= 500L) {
                renderedFps = fpsFrames * 1000.0 / dt
                fpsStartMs = now
                fpsFrames = 0
            }
        } catch (_: Exception) {
            // Surface may be tearing down concurrently.
        }
    }

    private fun initCursorShader() {
        val vsCode = "attribute vec2 aPos; void main() { gl_Position = vec4(aPos, 0.0, 1.0); }"
        val fsCode = "precision mediump float; uniform vec4 uColor; void main() { gl_FragColor = uColor; }"
        val vs = GLES20.glCreateShader(GLES20.GL_VERTEX_SHADER).also {
            GLES20.glShaderSource(it, vsCode); GLES20.glCompileShader(it)
        }
        val fs = GLES20.glCreateShader(GLES20.GL_FRAGMENT_SHADER).also {
            GLES20.glShaderSource(it, fsCode); GLES20.glCompileShader(it)
        }
        cursorProgram = GLES20.glCreateProgram().also {
            GLES20.glAttachShader(it, vs)
            GLES20.glAttachShader(it, fs)
            GLES20.glLinkProgram(it)
        }
        cursorPosAttr = GLES20.glGetAttribLocation(cursorProgram, "aPos")
        cursorColorUniform = GLES20.glGetUniformLocation(cursorProgram, "uColor")
        GLES20.glDeleteShader(vs)
        GLES20.glDeleteShader(fs)
    }

    private fun drawCursorOverlay(cur: CursorDrawState) {
        if (cursorProgram == 0) return
        val fw = viewW.toFloat().coerceAtLeast(1f)
        val fh = viewH.toFloat().coerceAtLeast(1f)
        val cx = cur.x - cur.hotX
        val cy = cur.y - cur.hotY
        fun nx(px: Float): Float = (px / fw) * 2f - 1f
        fun ny(py: Float): Float = 1f - (py / fh) * 2f

        val verts = if (cur.shape == "text") {
            floatArrayOf(
                nx(cx), ny(cy - 10f), nx(cx), ny(cy + 10f),
                nx(cx - 5f), ny(cy - 10f), nx(cx + 5f), ny(cy - 10f),
                nx(cx - 5f), ny(cy + 10f), nx(cx + 5f), ny(cy + 10f)
            )
        } else {
            // Crisp pointer arrow outline in NDC
            floatArrayOf(
                nx(cx), ny(cy), nx(cx), ny(cy + 22f),
                nx(cx), ny(cy + 22f), nx(cx + 6f), ny(cy + 16f),
                nx(cx + 6f), ny(cy + 16f), nx(cx + 11f), ny(cy + 25f),
                nx(cx + 11f), ny(cy + 25f), nx(cx + 15f), ny(cy + 23f),
                nx(cx + 15f), ny(cy + 23f), nx(cx + 10f), ny(cy + 14f),
                nx(cx + 10f), ny(cy + 14f), nx(cx + 18f), ny(cy + 14f),
                nx(cx + 18f), ny(cy + 14f), nx(cx), ny(cy)
            )
        }
        cursorBuf.clear()
        cursorBuf.put(verts).position(0)
        GLES20.glUseProgram(cursorProgram)
        GLES20.glEnableVertexAttribArray(cursorPosAttr)
        GLES20.glVertexAttribPointer(cursorPosAttr, 2, GLES20.GL_FLOAT, false, 0, cursorBuf)
        GLES20.glUniform4f(cursorColorUniform, 1f, 1f, 1f, 0.96f)
        GLES20.glLineWidth(3.0f)
        GLES20.glDrawArrays(GLES20.GL_LINES, 0, verts.size / 2)
        GLES20.glDisableVertexAttribArray(cursorPosAttr)
    }

    fun release() {
        Choreographer.getInstance().removeFrameCallback(this)
        surfaceReady = false
        latestFrames.values.forEach { it.release() }
        latestFrames.clear()
        renderThread?.quitSafely()
        renderThread = null
        renderHandler = null
    }
}
