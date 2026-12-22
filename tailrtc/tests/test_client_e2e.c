#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#include "tailrtc.h"
#include "tailrtc_client.h"
#include "tailrtc_internal.h"
#include "test_common.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <time.h>
#endif

static void e2e_sleep_ms(unsigned ms)
{
#if defined(_WIN32)
    Sleep(ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000u;
    ts.tv_nsec = (long)(ms % 1000u) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

typedef struct srv_state_s {
    _Atomic int connected;
    _Atomic int keyframe_reqs;
    _Atomic int dc_input_open;
    _Atomic int dc_mouse_open;
    _Atomic int dc_rx_count;
    _Atomic int last_dc_opcode;
} srv_state_t;

typedef struct cli_state_s {
    _Atomic int connected;
    _Atomic int dc_input_open;
    _Atomic int dc_mouse_open;
    _Atomic int dc_rx_count;
    _Atomic int last_dc_opcode;
    _Atomic int video_frames;
    _Atomic int keyframes;
    _Atomic size_t last_frame_len;
    _Atomic int audio_pkts;
    _Atomic int got_start_code;
} cli_state_t;

static void srv_on_conn(void *ud) { atomic_store(&((srv_state_t *)ud)->connected, 1); }
static void srv_on_kf(void *ud) { atomic_fetch_add(&((srv_state_t *)ud)->keyframe_reqs, 1); }
static void srv_on_dc_open(void *ud, const char *label)
{
    srv_state_t *s = (srv_state_t *)ud;
    if (label && strcmp(label, "mouse") == 0) atomic_store(&s->dc_mouse_open, 1);
    else atomic_store(&s->dc_input_open, 1);
}
static void srv_on_dc_msg(void *ud, const uint8_t *data, size_t len)
{
    srv_state_t *s = (srv_state_t *)ud;
    if (data && len > 0) atomic_store(&s->last_dc_opcode, data[0]);
    atomic_fetch_add(&s->dc_rx_count, 1);
}

static void cli_on_conn(void *ud) { atomic_store(&((cli_state_t *)ud)->connected, 1); }
static void cli_on_dc_open(void *ud, const char *label)
{
    cli_state_t *c = (cli_state_t *)ud;
    if (label && strcmp(label, "mouse") == 0) atomic_store(&c->dc_mouse_open, 1);
    else atomic_store(&c->dc_input_open, 1);
}
static void cli_on_dc_msg(void *ud, const char *label, const uint8_t *data, size_t len, int is_bin)
{
    (void)label;
    (void)is_bin;
    cli_state_t *c = (cli_state_t *)ud;
    if (data && len > 0) atomic_store(&c->last_dc_opcode, data[0]);
    atomic_fetch_add(&c->dc_rx_count, 1);
}
static void cli_on_video(void *ud, tailrtc_video_codec_t codec, const uint8_t *data, size_t len,
                         uint32_t ts, int is_kf, uint64_t arrival_us)
{
    (void)codec; (void)ts; (void)arrival_us;
    cli_state_t *c = (cli_state_t *)ud;
    if (len >= 4 && data[0] == 0 && data[1] == 0 && data[2] == 0 && data[3] == 1) {
        atomic_store(&c->got_start_code, 1);
    }
    atomic_store(&c->last_frame_len, len);
    if (is_kf) atomic_fetch_add(&c->keyframes, 1);
    atomic_fetch_add(&c->video_frames, 1);
}
static void cli_on_audio(void *ud, const uint8_t *opus, size_t len, uint32_t ts)
{
    (void)opus; (void)len; (void)ts;
    atomic_fetch_add(&((cli_state_t *)ud)->audio_pkts, 1);
}

static void run_loopback_e2e(int prefer_h265)
{
    printf("Testing tailrtc_client <-> tailrtc server E2E (%s)...\n", prefer_h265 ? "H.265" : "H.264");

    srv_state_t ss;
    memset(&ss, 0, sizeof(ss));
    cli_state_t cs;
    memset(&cs, 0, sizeof(cs));

    tailrtc_config_t scfg;
    memset(&scfg, 0, sizeof(scfg));
    scfg.user_data = &ss;
    scfg.on_connected = srv_on_conn;
    scfg.on_request_keyframe = srv_on_kf;
    scfg.on_datachannel_open = srv_on_dc_open;
    scfg.on_datachannel_message = srv_on_dc_msg;
    scfg.max_bitrate_bps = 20000000u;
    scfg.mtu = 1200u;
    scfg.tailscale_only = 0;

    tailrtc_t *srv = tailrtc_create(&scfg);
    CHECK(srv != NULL);
    tailrtc_set_preferred_codec(srv, prefer_h265 ? "H265" : "H264");

    tailrtc_client_config_t ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.user_data = &cs;
    ccfg.on_connected = cli_on_conn;
    ccfg.on_video_frame = cli_on_video;
    ccfg.on_audio_packet = cli_on_audio;
    ccfg.on_datachannel_open = cli_on_dc_open;
    ccfg.on_datachannel_message = cli_on_dc_msg;
    ccfg.prefer_h265 = prefer_h265;
    ccfg.enable_audio = 1;
    ccfg.tailscale_only = 0;

    tailrtc_client_t *cli = tailrtc_client_create(&ccfg);
    CHECK(cli != NULL);

    char offer[8192];
    char answer[8192];
    CHECK(tailrtc_client_create_offer(cli, "127.0.0.1", offer, sizeof(offer)) == 0);
    const char *host_ips[] = {"127.0.0.1"};
    CHECK(tailrtc_handle_offer(srv, offer, host_ips, 1, answer, sizeof(answer)) == 0);
    CHECK(tailrtc_client_set_answer(cli, answer) == 0);

    /* Wait for ICE + DTLS + SCTP + both DataChannels */
    uint64_t deadline = tailrtc_now_ms() + 6000ULL;
    while (tailrtc_now_ms() < deadline) {
        if (atomic_load(&ss.connected) && atomic_load(&cs.connected) &&
            atomic_load(&ss.dc_input_open) && atomic_load(&cs.dc_input_open) &&
            atomic_load(&ss.dc_mouse_open) && atomic_load(&cs.dc_mouse_open)) {
            break;
        }
        e2e_sleep_ms(10);
    }
    CHECK(atomic_load(&ss.connected) == 1);
    CHECK(atomic_load(&cs.connected) == 1);
    CHECK(atomic_load(&ss.dc_input_open) == 1);
    CHECK(atomic_load(&cs.dc_input_open) == 1);
    CHECK(atomic_load(&ss.dc_mouse_open) == 1);
    CHECK(atomic_load(&cs.dc_mouse_open) == 1);

    /* Send fragmented IDR frame (> 3000 bytes -> forces FU-A / HEVC FU across multiple RTP packets) */
    uint8_t frame[3200];
    size_t flen = 0;
    if (prefer_h265) {
        const uint8_t vps[] = {0, 0, 0, 1, 0x40, 0x01, 0x0C, 0x01, 0xFF, 0xFF};
        const uint8_t sps[] = {0, 0, 0, 1, 0x42, 0x01, 0x01, 0x01, 0x60, 0x00};
        const uint8_t pps[] = {0, 0, 0, 1, 0x44, 0x01, 0xC1, 0x72, 0xB4, 0x62};
        const uint8_t idr_hdr[] = {0, 0, 0, 1, 0x26, 0x01}; /* HEVC IDR_W_RADL (type 19) */
        memcpy(frame + flen, vps, sizeof(vps)); flen += sizeof(vps);
        memcpy(frame + flen, sps, sizeof(sps)); flen += sizeof(sps);
        memcpy(frame + flen, pps, sizeof(pps)); flen += sizeof(pps);
        memcpy(frame + flen, idr_hdr, sizeof(idr_hdr)); flen += sizeof(idr_hdr);
        memset(frame + flen, 0xAB, 3000); flen += 3000;
    } else {
        const uint8_t sps[] = {0, 0, 0, 1, 0x67, 0x64, 0x00, 0x32, 0xAC, 0xD9, 0x40, 0x50};
        const uint8_t pps[] = {0, 0, 0, 1, 0x68, 0xEB, 0xEC, 0xB2};
        const uint8_t idr_hdr[] = {0, 0, 0, 1, 0x65};
        memcpy(frame + flen, sps, sizeof(sps)); flen += sizeof(sps);
        memcpy(frame + flen, pps, sizeof(pps)); flen += sizeof(pps);
        memcpy(frame + flen, idr_hdr, sizeof(idr_hdr)); flen += sizeof(idr_hdr);
        memset(frame + flen, 0xCD, 3000); flen += 3000;
    }

    tailrtc_video_frame_t vf;
    memset(&vf, 0, sizeof(vf));
    vf.codec = prefer_h265 ? TAILRTC_CODEC_H265 : TAILRTC_CODEC_H264;
    vf.data = frame;
    vf.len = flen;
    vf.is_avcc = 0;
    vf.rtp_timestamp_90khz = 90000u;
    vf.is_keyframe = 1;
    CHECK(tailrtc_send_video_frame_ex(srv, &vf) >= 3);

    /* Send an Opus audio packet */
    const uint8_t opus_pkt[24] = {0xFC, 1, 2, 3, 4, 5, 6, 7};
    CHECK(tailrtc_send_audio_packet(srv, opus_pkt, sizeof(opus_pkt), 48000u) == 0);

    /* Request keyframe (RTCP PLI) */
    tailrtc_client_request_keyframe(cli);

    /* Bidirectional DataChannel: client -> server (0x01 move, 0x09 buttonUpNoWarp), server -> client (0x17 cursor) */
    uint8_t move_pkt[10] = {0x01, 0, 0x00, 0x80, 0x00, 0x80, 1, 0, 0, 0};
    CHECK(tailrtc_client_send_dc_binary(cli, "mouse", move_pkt, sizeof(move_pkt)) == 0);
    uint8_t nw_pkt[3] = {0x09, 0, 0};
    CHECK(tailrtc_client_send_dc_binary(cli, "input", nw_pkt, sizeof(nw_pkt)) == 0);
    uint8_t cur_pkt[12] = {0x17, 0x03, 0x00, 0x40, 0x00, 0x40, 0, 0, 0, 0, 1, 0};
    CHECK(tailrtc_send_datachannel_binary(srv, cur_pkt, sizeof(cur_pkt)) == 0);

    deadline = tailrtc_now_ms() + 4000ULL;
    while (tailrtc_now_ms() < deadline) {
        if (atomic_load(&cs.video_frames) >= 1 &&
            atomic_load(&cs.audio_pkts) >= 1 &&
            atomic_load(&ss.keyframe_reqs) >= 1 &&
            atomic_load(&ss.dc_rx_count) >= 2 &&
            atomic_load(&cs.dc_rx_count) >= 1) {
            break;
        }
        e2e_sleep_ms(10);
    }

    CHECK(atomic_load(&cs.video_frames) >= 1);
    CHECK(atomic_load(&cs.keyframes) >= 1);
    CHECK(atomic_load(&cs.got_start_code) == 1);
    CHECK(atomic_load(&cs.last_frame_len) >= 3000u);
    CHECK(atomic_load(&cs.audio_pkts) >= 1);
    CHECK(atomic_load(&ss.keyframe_reqs) >= 1);
    CHECK(atomic_load(&ss.dc_rx_count) >= 2);
    CHECK(atomic_load(&cs.dc_rx_count) >= 1);
    CHECK(atomic_load(&cs.last_dc_opcode) == 0x17);

    tailrtc_client_stats_t cst;
    tailrtc_client_get_stats(cli, &cst);
    CHECK(cst.connected == 1 && cst.ice_connected == 1 && cst.dtls_connected == 1 && cst.sctp_connected == 1);
    CHECK(cst.dc_input_open == 1 && cst.dc_mouse_open == 1);
    CHECK(cst.frames_received >= 1 && cst.keyframes_received >= 1);
    CHECK(cst.audio_packets_received >= 1);
    CHECK(cst.plis_sent >= 1);
    CHECK(cst.negotiated_codec == (prefer_h265 ? TAILRTC_CODEC_H265 : TAILRTC_CODEC_H264));

    tailrtc_client_destroy(cli);
    tailrtc_destroy(srv);
    printf("  PASS (%s): frames=%llu keyframes=%llu audio=%llu rtt=%.2fms\n",
           prefer_h265 ? "H.265" : "H.264",
           (unsigned long long)cst.frames_received,
           (unsigned long long)cst.keyframes_received,
           (unsigned long long)cst.audio_packets_received,
           cst.rtt_ms);
}

int main(void)
{
    run_loopback_e2e(0); /* H.264 */
    run_loopback_e2e(1); /* H.265 */
    printf("test_client_e2e: ALL PASSED\n");
    return 0;
}
