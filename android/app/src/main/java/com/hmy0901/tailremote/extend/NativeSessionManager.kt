package com.hmy0901.tailremote.extend

import android.content.Context
import android.os.SystemClock
import org.webrtc.DataChannel
import org.webrtc.DefaultVideoDecoderFactory
import org.webrtc.DefaultVideoEncoderFactory
import org.webrtc.EglBase
import org.webrtc.IceCandidate
import org.webrtc.MediaConstraints
import org.webrtc.MediaStream
import org.webrtc.MediaStreamTrack
import org.webrtc.PeerConnection
import org.webrtc.PeerConnectionFactory
import org.webrtc.RtpReceiver
import org.webrtc.SdpObserver
import org.webrtc.SessionDescription
import org.webrtc.VideoFrame
import org.webrtc.VideoSink
import org.webrtc.VideoTrack
import org.webrtc.audio.JavaAudioDeviceModule
import java.nio.ByteBuffer
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Executors
import java.util.concurrent.ScheduledExecutorService
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Native multi-stream WebRTC session manager powered by libwebrtc (hardware MediaCodec + Opus).
 * One independent PeerConnection per active display — ZERO WebView!
 */
class NativeSessionManager(
    context: Context,
    val eglBase: EglBase,
    val apiClient: HostApiClient,
    private val store: ConnectionStore,
    private val onVideoFrame: (displayId: String, frame: VideoFrame) -> Unit,
    private val onStateChanged: (status: String, connectedCount: Int) -> Unit,
    private val onDiagnosticsUpdated: (diag: DiagnosticsSnapshot) -> Unit
) {

    data class DiagnosticsSnapshot(
        val connected: Boolean = false,
        val activeStreams: Int = 0,
        val videoCodec: String = "H.264",
        val networkPath: String = "Tailscale",
        val captureFps: Double = 0.0,
        val encodeFps: Double = 0.0,
        val decodeFps: Double = 0.0,
        val renderFps: Double = 0.0,
        val rttMs: Double = 0.0,
        val estE2eMs: Double = 0.0,
        val hostCaptureMs: Double = 0.0,
        val hostEncodeMs: Double = 0.0,
        val bitrateMbps: Double = 0.0,
        val hostRamMb: Double = 0.0,
        val staleDrops: Int = 0,
        val appPssMb: Double = 0.0
    )

    private class StreamHandle(
        val displayId: String,
        val isAudioOwner: Boolean,
        var sessionId: String = "",
        var pc: PeerConnection? = null,
        var dcInput: DataChannel? = null,
        var dcMouse: DataChannel? = null,
        var videoSink: VideoSink? = null,
        var videoTrack: VideoTrack? = null,
        @Volatile var paused: Boolean = false,
        @Volatile var pingRttMs: Double = 0.0,
        @Volatile var remoteStats: HostApiClient.RemoteStats = HostApiClient.RemoteStats(),
        @Volatile var decodedFramesWindow: Int = 0,
        @Volatile var lastWindowMs: Long = SystemClock.elapsedRealtime(),
        @Volatile var decodeFps: Double = 0.0
    )

    val cursorController = CursorSyncController()

    private val appContext = context.applicationContext
    private val factory: PeerConnectionFactory
    private val streams = ConcurrentHashMap<String, StreamHandle>()
    private val worker: ScheduledExecutorService = Executors.newSingleThreadScheduledExecutor()
    private val disposed = AtomicBoolean(false)

    @Volatile
    var displays: List<WorkspaceLayoutEngine.DisplayInfo> = emptyList()
    @Volatile
    var hostName: String = ""
    @Volatile
    var renderFpsProvider: () -> Double = { 0.0 }

    init {
        PeerConnectionFactory.initialize(
            PeerConnectionFactory.InitializationOptions.builder(appContext)
                .setEnableInternalTracer(false)
                .createInitializationOptions()
        )
        val decoderFactory = DefaultVideoDecoderFactory(eglBase.eglBaseContext)
        val encoderFactory = DefaultVideoEncoderFactory(eglBase.eglBaseContext, true, true)
        val audioModule = JavaAudioDeviceModule.builder(appContext)
            .setUseHardwareAcousticEchoCanceler(false)
            .setUseHardwareNoiseSuppressor(false)
            .createAudioDeviceModule()
        factory = PeerConnectionFactory.builder()
            .setVideoDecoderFactory(decoderFactory)
            .setVideoEncoderFactory(encoderFactory)
            .setAudioDeviceModule(audioModule)
            .createPeerConnectionFactory()
        audioModule.release()

        cursorController.onLatencyPong = { displayId, clientTsUs, _ ->
            val nowUs = SystemClock.elapsedRealtimeNanos() / 1000L
            if (nowUs >= clientTsUs) {
                val rtt = (nowUs - clientTsUs) / 1000.0
                streams[displayId]?.let { h ->
                    h.pingRttMs = if (h.pingRttMs <= 0.0) rtt else (h.pingRttMs * 0.65 + rtt * 0.35)
                }
            }
        }

        worker.scheduleAtFixedRate({ pollTelemetry() }, 1, 1, TimeUnit.SECONDS)
    }

    fun startForDisplays(
        allDisplays: List<WorkspaceLayoutEngine.DisplayInfo>,
        visibleIndices: List<Int>,
        onComplete: (ok: Boolean, error: String) -> Unit
    ) {
        worker.execute {
            displays = allDisplays
            var anyOk = false
            var lastErr = ""
            for ((i, idx) in visibleIndices.withIndex()) {
                val d = allDisplays.getOrNull(idx) ?: continue
                val (ok, err) = openStreamBlocking(d.id, isAudioOwner = (i == 0), totalStreams = visibleIndices.size)
                if (ok) anyOk = true else lastErr = err
            }
            onStateChanged(if (anyOk) "Connected" else lastErr, streams.size)
            onComplete(anyOk, lastErr)
        }
    }

    fun syncVisibleDisplays(
        allDisplays: List<WorkspaceLayoutEngine.DisplayInfo>,
        visibleIndices: List<Int>
    ) {
        worker.execute {
            displays = allDisplays
            val visibleIds = visibleIndices.mapNotNull { allDisplays.getOrNull(it)?.id }.toSet()
            for ((id, h) in streams) {
                val wantVis = id in visibleIds
                if (wantVis && h.paused) {
                    h.paused = false
                    apiClient.updateStream(h.sessionId, store.preferredFps, store.perfProfile, paused = false)
                    sendText(id, "request-keyframe")
                } else if (!wantVis && !h.paused) {
                    h.paused = true
                    apiClient.updateStream(h.sessionId, store.preferredFps, store.perfProfile, paused = true)
                }
            }
            for (vid in visibleIds) {
                if (!streams.containsKey(vid)) {
                    openStreamBlocking(vid, isAudioOwner = streams.isEmpty(), totalStreams = visibleIds.size)
                }
            }
            onStateChanged("Connected", streams.count { !it.value.paused })
        }
    }

    fun addVirtualDisplay(onDone: (ok: Boolean, error: String) -> Unit) {
        worker.execute {
            val res = apiClient.createOrReuseVirtualDisplay(store.clientId, 1920, 1080)
            if (!res.ok) {
                onDone(false, res.error)
                return@execute
            }
            val st = apiClient.fetchStatus()
            if (!st.ok) {
                onDone(false, st.error)
                return@execute
            }
            displays = st.displays
            onDone(true, "")
        }
    }

    fun applyStreamSettings(fps: Int, profile: String) {
        worker.execute {
            for (h in streams.values) {
                apiClient.updateStream(h.sessionId, fps, profile, h.paused)
            }
        }
    }

    fun sendBinary(displayId: String, channel: String, data: ByteArray) {
        val h = streams[displayId] ?: return
        val dc = if (channel == "mouse") h.dcMouse else h.dcInput
        if (dc != null && dc.state() == DataChannel.State.OPEN) {
            dc.send(DataChannel.Buffer(ByteBuffer.wrap(data), true))
        }
    }

    fun sendBinaryAll(channel: String, data: ByteArray) {
        streams.keys.forEach { sendBinary(it, channel, data) }
    }

    fun sendText(displayId: String, text: String) {
        val h = streams[displayId] ?: return
        val dc = h.dcInput
        if (dc != null && dc.state() == DataChannel.State.OPEN) {
            dc.send(DataChannel.Buffer(ByteBuffer.wrap(text.toByteArray(Charsets.UTF_8)), false))
        }
    }

    fun sendTextAll(text: String) {
        streams.keys.forEach { sendText(it, text) }
    }

    fun releaseAllInputs() {
        sendTextAll("release-inputs")
    }

    private fun openStreamBlocking(displayId: String, isAudioOwner: Boolean, totalStreams: Int): Pair<Boolean, String> {
        val rtcConfig = PeerConnection.RTCConfiguration(emptyList()).apply {
            sdpSemantics = PeerConnection.SdpSemantics.UNIFIED_PLAN
            bundlePolicy = PeerConnection.BundlePolicy.MAXBUNDLE
            rtcpMuxPolicy = PeerConnection.RtcpMuxPolicy.REQUIRE
        }
        val handle = StreamHandle(displayId = displayId, isAudioOwner = isAudioOwner)
        val sink = VideoSink { frame ->
            handle.decodedFramesWindow++
            val now = SystemClock.elapsedRealtime()
            val dt = now - handle.lastWindowMs
            if (dt >= 500L) {
                handle.decodeFps = handle.decodedFramesWindow * 1000.0 / dt
                handle.decodedFramesWindow = 0
                handle.lastWindowMs = now
            }
            onVideoFrame(displayId, frame)
        }
        handle.videoSink = sink

        val pc = factory.createPeerConnection(rtcConfig, object : PeerConnection.Observer {
            override fun onSignalingChange(state: PeerConnection.SignalingState?) = Unit
            override fun onIceConnectionChange(state: PeerConnection.IceConnectionState?) {
                if (state == PeerConnection.IceConnectionState.CONNECTED) {
                    onStateChanged("Connected", streams.count { !it.value.paused })
                } else if (state == PeerConnection.IceConnectionState.DISCONNECTED ||
                    state == PeerConnection.IceConnectionState.FAILED
                ) {
                    onStateChanged(state.name, streams.count { !it.value.paused })
                }
            }
            override fun onIceConnectionReceivingChange(b: Boolean) = Unit
            override fun onIceGatheringChange(state: PeerConnection.IceGatheringState?) = Unit
            override fun onIceCandidate(c: IceCandidate?) = Unit
            override fun onIceCandidatesRemoved(arr: Array<out IceCandidate>?) = Unit
            override fun onAddStream(stream: MediaStream?) = Unit
            override fun onRemoveStream(stream: MediaStream?) = Unit
            override fun onDataChannel(dc: DataChannel?) = Unit
            override fun onRenegotiationNeeded() = Unit
            override fun onAddTrack(receiver: RtpReceiver?, streamsArr: Array<out MediaStream>?) {
                val track = receiver?.track()
                if (track is VideoTrack) {
                    handle.videoTrack = track
                    track.addSink(sink)
                }
            }
        }) ?: return false to "PeerConnection creation failed"
        handle.pc = pc

        val dcInput = pc.createDataChannel("input", DataChannel.Init().apply { ordered = true })
        val dcMouse = pc.createDataChannel("mouse", DataChannel.Init().apply {
            ordered = false
            maxRetransmits = 0
        })
        handle.dcInput = dcInput
        handle.dcMouse = dcMouse

        dcInput.registerObserver(object : DataChannel.Observer {
            override fun onBufferedAmountChange(l: Long) = Unit
            override fun onStateChange() = Unit
            override fun onMessage(buffer: DataChannel.Buffer) {
                if (buffer.binary) {
                    val bytes = ByteArray(buffer.data.remaining())
                    buffer.data.get(bytes)
                    cursorController.onBinaryMessage(displayId, bytes)
                }
            }
        })

        // Recv-only transceivers matching Windows Host tailrtc SDP contract
        pc.addTransceiver(MediaStreamTrack.MediaType.MEDIA_TYPE_VIDEO).apply {
            direction = org.webrtc.RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
        }
        if (isAudioOwner) {
            pc.addTransceiver(MediaStreamTrack.MediaType.MEDIA_TYPE_AUDIO).apply {
                direction = org.webrtc.RtpTransceiver.RtpTransceiverDirection.RECV_ONLY
            }
        }

        val constraints = MediaConstraints().apply {
            mandatory.add(MediaConstraints.KeyValuePair("OfferToReceiveVideo", "true"))
            mandatory.add(MediaConstraints.KeyValuePair("OfferToReceiveAudio", if (isAudioOwner) "true" else "false"))
        }

        val offerLatch = CountDownLatch(1)
        var offerSdp: SessionDescription? = null
        var sdpErr = ""
        pc.createOffer(object : SdpObserver {
            override fun onCreateSuccess(desc: SessionDescription) {
                offerSdp = desc
                pc.setLocalDescription(object : SdpObserver {
                    override fun onCreateSuccess(p0: SessionDescription?) = Unit
                    override fun onSetSuccess() = offerLatch.countDown()
                    override fun onCreateFailure(err: String?) { sdpErr = err ?: ""; offerLatch.countDown() }
                    override fun onSetFailure(err: String?) { sdpErr = err ?: ""; offerLatch.countDown() }
                }, desc)
            }
            override fun onSetSuccess() = Unit
            override fun onCreateFailure(err: String?) { sdpErr = err ?: ""; offerLatch.countDown() }
            override fun onSetFailure(err: String?) { sdpErr = err ?: ""; offerLatch.countDown() }
        }, constraints)
        offerLatch.await(5, TimeUnit.SECONDS)

        val localDesc = pc.localDescription ?: offerSdp
            ?: run { pc.dispose(); return false to sdpErr.ifEmpty { "SDP offer timeout" } }

        val bitrateCap = if (totalStreams > 1) 25 else 40
        val ans = apiClient.sendOffer(
            offerSdp = localDesc.description,
            displayId = displayId,
            clientId = store.clientId,
            fps = store.preferredFps,
            profile = store.perfProfile,
            audio = isAudioOwner,
            preferH265 = store.preferH265,
            maxBitrateMbps = bitrateCap
        )
        if (!ans.ok) {
            pc.dispose()
            return false to ans.error
        }
        handle.sessionId = ans.sessionId

        val setLatch = CountDownLatch(1)
        var answerOk = false
        pc.setRemoteDescription(object : SdpObserver {
            override fun onCreateSuccess(p0: SessionDescription?) = Unit
            override fun onSetSuccess() { answerOk = true; setLatch.countDown() }
            override fun onCreateFailure(err: String?) { sdpErr = err ?: ""; setLatch.countDown() }
            override fun onSetFailure(err: String?) { sdpErr = err ?: ""; setLatch.countDown() }
        }, SessionDescription(SessionDescription.Type.ANSWER, ans.answerSdp))
        setLatch.await(5, TimeUnit.SECONDS)

        if (!answerOk) {
            apiClient.closeSession(ans.sessionId)
            pc.dispose()
            return false to sdpErr.ifEmpty { "SDP answer rejected" }
        }
        streams[displayId] = handle
        return true to ""
    }

    private fun pollTelemetry() {
        if (disposed.get() || streams.isEmpty()) return
        val nowUs = SystemClock.elapsedRealtimeNanos() / 1000L
        val ping = NativeInputController.Wire.latencyPing(nowUs)
        var active = 0
        var sumCapFps = 0.0
        var sumEncFps = 0.0
        var sumDecFps = 0.0
        var sumCapMs = 0.0
        var sumEncMs = 0.0
        var sumBitrate = 0.0
        var bestRtt = 0.0
        var hostRam = 0.0
        var staleDrops = 0
        var codec = if (store.preferH265) "H.265" else "H.264"
        var netPath = if (apiClient.originKey.startsWith("http://")) "LAN Direct" else "Tailscale"

        for ((id, h) in streams) {
            if (h.paused) continue
            active++
            sendBinary(id, "input", ping)
            val rs = apiClient.fetchSessionStats(h.sessionId)
            if (rs.ok) h.remoteStats = rs
            sumCapFps += h.remoteStats.captureFps
            sumEncFps += h.remoteStats.encodeFps
            sumDecFps += h.decodeFps
            sumCapMs += h.remoteStats.avgCaptureMs
            sumEncMs += h.remoteStats.avgEncodeMs
            sumBitrate += h.remoteStats.targetBitrate / 1_000_000.0
            staleDrops += h.remoteStats.staleDrops
            if (h.remoteStats.hostRamMb > hostRam) hostRam = h.remoteStats.hostRamMb
            if (h.remoteStats.encoderImpl.contains("hevc", ignoreCase = true)) codec = "H.265"
            if (h.remoteStats.networkPath.isNotEmpty()) netPath = h.remoteStats.networkPath
            val rtt = if (h.pingRttMs > 0.0) h.pingRttMs else h.remoteStats.rttMs
            if (rtt > 0.0 && (bestRtt <= 0.0 || rtt < bestRtt)) bestRtt = rtt
        }

        val dbg = android.os.Debug.MemoryInfo()
        android.os.Debug.getMemoryInfo(dbg)
        val pssMb = dbg.totalPss / 1024.0

        val capMs = if (active > 0) sumCapMs / active else 0.0
        val encMs = if (active > 0) sumEncMs / active else 0.0
        val estE2e = if (active > 0) capMs + encMs + (bestRtt * 0.5) + 8.0 else 0.0

        onDiagnosticsUpdated(
            DiagnosticsSnapshot(
                connected = active > 0,
                activeStreams = active,
                videoCodec = codec,
                networkPath = netPath,
                captureFps = if (active > 0) sumCapFps / active else 0.0,
                encodeFps = if (active > 0) sumEncFps / active else 0.0,
                decodeFps = if (active > 0) sumDecFps / active else 0.0,
                renderFps = renderFpsProvider(),
                rttMs = bestRtt,
                estE2eMs = estE2e,
                hostCaptureMs = capMs,
                hostEncodeMs = encMs,
                bitrateMbps = sumBitrate,
                hostRamMb = hostRam,
                staleDrops = staleDrops,
                appPssMb = pssMb
            )
        )
    }

    fun disconnectAll() {
        val snapshot = streams.values.toList()
        streams.clear()
        cursorController.reset()
        snapshot.forEach { h ->
            try {
                if (h.dcInput?.state() == DataChannel.State.OPEN) {
                    h.dcInput?.send(DataChannel.Buffer(ByteBuffer.wrap("release-inputs".toByteArray()), false))
                }
                h.videoTrack?.removeSink(h.videoSink)
                h.dcInput?.dispose()
                h.dcMouse?.dispose()
                h.pc?.dispose()
            } catch (_: Exception) {}
            worker.execute { apiClient.closeSession(h.sessionId) }
        }
    }

    fun dispose() {
        if (disposed.getAndSet(true)) return
        disconnectAll()
        worker.shutdown()
        factory.dispose()
    }
}
