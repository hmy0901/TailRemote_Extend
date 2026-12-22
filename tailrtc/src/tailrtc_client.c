#include "tailrtc_client.h"
#include "tailrtc_internal.h"
#include "sctp_internal.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <process.h>
#include <mswsock.h>
#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
#else
#include <fcntl.h>
#include <poll.h>
#include <strings.h>
#include <time.h>
#endif

#define NTP_UNIX_EPOCH_DELTA 2208988800ULL

struct tailrtc_client_s {
    tailrtc_client_config_t cfg;
    tailrtc_sock_t sock;
    uint16_t local_port;
    int is_ipv6;

    char local_ufrag[16];
    char local_pwd[32];
    char remote_ufrag[128];
    char remote_pwd[128];
    char remote_fp[128];
    uint64_t ice_tie_breaker;
    uint32_t local_ssrc;

    uint8_t video_pt;
    uint8_t rtx_pt;
    uint8_t audio_pt;
    uint32_t remote_video_ssrc;
    uint32_t remote_rtx_ssrc;
    uint32_t remote_audio_ssrc;
    tailrtc_video_codec_t negotiated_codec;
    int remote_is_dtls_passive;

    struct sockaddr_storage remote_addr;
    socklen_t remote_addr_len;
    int has_remote_addr;

    tailrtc_dtls_t *dtls;
    tailrtc_srtp_t *srtp;
    tailrtc_sctp_t *sctp;
    tailrtc_depack_t *depack;

    uint8_t stun_tx_id[12];
    tailrtc_stun_tx_t stun_tx;
    int dcep_sent;
    _Atomic int dc_input_open;
    _Atomic int dc_mouse_open;

    /* RTCP RTT tracking (from server SR) */
    uint32_t last_sr_ntp_mid;
    uint64_t last_sr_rx_us;
    uint32_t video_highest_seq;
    uint32_t video_seq_cycles;
    int video_has_seq;
    uint32_t video_pkts_at_rr;
    uint32_t video_expected_at_rr;
    uint64_t video_total_lost;

    /* Flags & lifecycle */
    _Atomic int stop_flag;
    _Atomic int want_pli;
    _Atomic int connected;
    _Atomic int ice_connected;
    _Atomic int dtls_connected;
    _Atomic int sctp_connected;
    int io_started;
#if defined(_WIN32)
    HANDLE io_thread;
#else
    pthread_t io_thread;
#endif

    tailrtc_mutex_t stats_lock;
    tailrtc_client_stats_t stats;
};

#if defined(_WIN32)
static tailrtc_once_t g_cli_wsa_once = TAILRTC_ONCE_INIT;
static void cli_wsa_init(void)
{
    WSADATA wsa;
    (void)WSAStartup(MAKEWORD(2, 2), &wsa);
}
#endif

static void set_cli_nonblock(tailrtc_sock_t s)
{
#if defined(_WIN32)
    u_long one = 1;
    (void)ioctlsocket(s, FIONBIO, &one);
    BOOL new_behavior = FALSE;
    DWORD bytes = 0;
    (void)WSAIoctl(s, SIO_UDP_CONNRESET, &new_behavior, sizeof(new_behavior), NULL, 0, &bytes, NULL, NULL);
#else
    int fl = fcntl(s, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(s, F_SETFL, fl | O_NONBLOCK);
#endif
}

static int rand_alnum_cli(char *out, size_t count)
{
    static const char k_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    uint8_t raw[64];
    if (count >= sizeof(raw)) count = sizeof(raw) - 1u;
    if (tailrtc_random_bytes(raw, count) != 0) return -1;
    for (size_t i = 0; i < count; i++) out[i] = k_chars[raw[i] % (sizeof(k_chars) - 1u)];
    out[count] = '\0';
    return 0;
}

static void on_depack_frame(void *ctx,
                            tailrtc_video_codec_t codec,
                            const uint8_t *annexb_data,
                            size_t len,
                            uint32_t rtp_ts_90khz,
                            int is_keyframe,
                            uint64_t arrival_us)
{
    tailrtc_client_t *cli = (tailrtc_client_t *)ctx;
    tailrtc_mutex_lock(&cli->stats_lock);
    cli->stats.frames_received++;
    if (is_keyframe) cli->stats.keyframes_received++;
    tailrtc_mutex_unlock(&cli->stats_lock);
    if (cli->cfg.on_video_frame) {
        cli->cfg.on_video_frame(cli->cfg.user_data, codec, annexb_data, len, rtp_ts_90khz, is_keyframe, arrival_us);
    }
}

static int cli_dtls_send(void *ctx, const uint8_t *buf, size_t len)
{
    tailrtc_client_t *cli = (tailrtc_client_t *)ctx;
    if (!cli->has_remote_addr) return -1;
    ssize_t n = tailrtc_sendto(cli->sock, buf, len, 0,
                               (const struct sockaddr *)&cli->remote_addr, cli->remote_addr_len);
    return (n < 0) ? -1 : (int)n;
}

static int cli_sctp_send(void *ctx, const uint8_t *buf, size_t len)
{
    tailrtc_client_t *cli = (tailrtc_client_t *)ctx;
    if (!cli->dtls || !tailrtc_dtls_is_connected(cli->dtls)) return -1;
    return tailrtc_dtls_write_app_data(cli->dtls, buf, len);
}

static void cli_send_dcep_open(tailrtc_client_t *cli, uint16_t stream_id, const char *label,
                               int reliable_ordered, uint64_t now_ms)
{
    size_t l = strlen(label);
    uint8_t msg[128];
    if (12u + l > sizeof(msg)) return;
    msg[0] = DCEP_TYPE_OPEN;
    msg[1] = reliable_ordered ? 0x00u : 0x81u; /* DATA_CHANNEL_RELIABLE or PARTIAL_RELIABLE_REXMIT_UNORDERED */
    tailrtc_wr_be16(msg + 2, 0u);              /* priority */
    tailrtc_wr_be32(msg + 4, 0u);              /* reliability parameter (0 maxRetransmits) */
    tailrtc_wr_be16(msg + 8, (uint16_t)l);
    tailrtc_wr_be16(msg + 10, 0u);
    memcpy(msg + 12, label, l);
    (void)tailrtc_sctp_send_message(cli->sctp, stream_id, SCTP_PPID_DCEP, msg, 12u + l, now_ms);
}

static const char *stream_label_for_id(uint16_t sid)
{
    if (sid == 2u) return "mouse";
    return "input";
}

static void cli_on_dc_open(void *ctx, uint16_t stream_id, const char *label)
{
    tailrtc_client_t *cli = (tailrtc_client_t *)ctx;
    const char *eff = (label && label[0] != '\0') ? label : stream_label_for_id(stream_id);
    if (strcmp(eff, "mouse") == 0 || stream_id == 2u) {
        atomic_store_explicit(&cli->dc_mouse_open, 1, memory_order_release);
    } else {
        atomic_store_explicit(&cli->dc_input_open, 1, memory_order_release);
    }
    if (cli->cfg.on_datachannel_open) {
        cli->cfg.on_datachannel_open(cli->cfg.user_data, eff);
    }
}

static void cli_on_dc_msg(void *ctx, uint16_t stream_id, uint32_t ppid, const uint8_t *data, size_t len)
{
    tailrtc_client_t *cli = (tailrtc_client_t *)ctx;
    if (!cli->cfg.on_datachannel_message) return;
    int is_bin = (ppid == SCTP_PPID_BINARY || ppid == SCTP_PPID_BINARY_EMPTY) ? 1 : 0;
    cli->cfg.on_datachannel_message(cli->cfg.user_data, stream_label_for_id(stream_id), data, len, is_bin);
}

static void cli_send_rtcp_pli(tailrtc_client_t *cli)
{
    if (!cli->srtp || cli->remote_video_ssrc == 0 || !cli->has_remote_addr) return;
    uint8_t pli[64];
    memset(pli, 0, sizeof(pli));
    pli[0] = 0x81u; /* V=2, FMT=1 (PLI) */
    pli[1] = 206u;  /* PT=206 (PSFB) */
    tailrtc_wr_be16(pli + 2, 2u);
    tailrtc_wr_be32(pli + 4, cli->local_ssrc);
    tailrtc_wr_be32(pli + 8, cli->remote_video_ssrc);
    int len = 12;
    if (tailrtc_srtp_protect_rtcp(cli->srtp, pli, &len, (int)sizeof(pli)) == 0) {
        (void)tailrtc_sendto(cli->sock, pli, (size_t)len, 0,
                             (const struct sockaddr *)&cli->remote_addr, cli->remote_addr_len);
        tailrtc_mutex_lock(&cli->stats_lock);
        cli->stats.plis_sent++;
        tailrtc_mutex_unlock(&cli->stats_lock);
    }
}

static void cli_send_rtcp_nack(tailrtc_client_t *cli, const uint16_t *seqs, size_t count)
{
    if (!cli->srtp || cli->remote_video_ssrc == 0 || !cli->has_remote_addr || count == 0) return;
    uint8_t pkt[256];
    size_t fci_count = 0;
    size_t i = 0;
    while (i < count && 12u + (fci_count + 1u) * 4u + 32u <= sizeof(pkt)) {
        uint16_t pid = seqs[i++];
        uint16_t blp = 0;
        while (i < count) {
            uint16_t d = (uint16_t)(seqs[i] - pid);
            if (d >= 1u && d <= 16u) {
                blp |= (uint16_t)(1u << (d - 1u));
                i++;
            } else {
                break;
            }
        }
        tailrtc_wr_be16(pkt + 12u + fci_count * 4u, pid);
        tailrtc_wr_be16(pkt + 12u + fci_count * 4u + 2u, blp);
        fci_count++;
    }
    if (fci_count == 0) return;
    pkt[0] = 0x81u; /* V=2, FMT=1 (NACK) */
    pkt[1] = 205u;  /* PT=205 (RTPFB) */
    tailrtc_wr_be16(pkt + 2, (uint16_t)(2u + fci_count));
    tailrtc_wr_be32(pkt + 4, cli->local_ssrc);
    tailrtc_wr_be32(pkt + 8, cli->remote_video_ssrc);
    int len = (int)(12u + fci_count * 4u);
    if (tailrtc_srtp_protect_rtcp(cli->srtp, pkt, &len, (int)sizeof(pkt)) == 0) {
        (void)tailrtc_sendto(cli->sock, pkt, (size_t)len, 0,
                             (const struct sockaddr *)&cli->remote_addr, cli->remote_addr_len);
        tailrtc_mutex_lock(&cli->stats_lock);
        cli->stats.nacks_sent += fci_count;
        tailrtc_mutex_unlock(&cli->stats_lock);
    }
}

static void cli_send_rtcp_rr(tailrtc_client_t *cli, uint64_t now_us)
{
    if (!cli->srtp || cli->remote_video_ssrc == 0 || !cli->has_remote_addr) return;
    uint8_t pkt[96];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x81u; /* V=2, RC=1 */
    pkt[1] = 201u;  /* PT=RR */
    tailrtc_wr_be16(pkt + 2, 7u); /* (32/4) - 1 = 7 */
    tailrtc_wr_be32(pkt + 4, cli->local_ssrc);
    tailrtc_wr_be32(pkt + 8, cli->remote_video_ssrc);

    uint32_t ext_hi = cli->video_has_seq ? ((cli->video_seq_cycles << 16) | cli->video_highest_seq) : 0u;
    uint32_t dlsr = 0u;
    if (cli->last_sr_ntp_mid != 0u && now_us >= cli->last_sr_rx_us) {
        uint64_t delta_us = now_us - cli->last_sr_rx_us;
        dlsr = (uint32_t)((delta_us * 65536ULL) / 1000000ULL);
    }
    tailrtc_wr_be32(pkt + 16, ext_hi);
    tailrtc_wr_be32(pkt + 24, cli->last_sr_ntp_mid);
    tailrtc_wr_be32(pkt + 28, dlsr);

    int len = 32;
    if (tailrtc_srtp_protect_rtcp(cli->srtp, pkt, &len, (int)sizeof(pkt)) == 0) {
        (void)tailrtc_sendto(cli->sock, pkt, (size_t)len, 0,
                             (const struct sockaddr *)&cli->remote_addr, cli->remote_addr_len);
        tailrtc_mutex_lock(&cli->stats_lock);
        cli->stats.rtcp_rr_sent++;
        tailrtc_mutex_unlock(&cli->stats_lock);
    }
}

static void cli_handle_rtcp(tailrtc_client_t *cli, uint8_t *buf, int len, uint64_t now_us)
{
    if (!cli->srtp) return;
    if (tailrtc_srtp_unprotect_rtcp(cli->srtp, buf, &len) != 0 || len < 8) return;
    size_t off = 0;
    while (off + 4u <= (size_t)len) {
        uint8_t v = (uint8_t)(buf[off] >> 6);
        uint8_t pt = buf[off + 1];
        uint16_t words = tailrtc_rd_be16(buf + off + 2);
        size_t pkt_bytes = ((size_t)words + 1u) * 4u;
        if (v != 2u || pkt_bytes > (size_t)len - off) break;
        if (pt == 200u && pkt_bytes >= 28u) {
            uint32_t ssrc = tailrtc_rd_be32(buf + off + 4u);
            if (ssrc == cli->remote_video_ssrc || cli->remote_video_ssrc == 0) {
                uint32_t ntp_msw = tailrtc_rd_be32(buf + off + 8u);
                uint32_t ntp_lsw = tailrtc_rd_be32(buf + off + 12u);
                cli->last_sr_ntp_mid = ((ntp_msw & 0xFFFFu) << 16) | ((ntp_lsw >> 16) & 0xFFFFu);
                cli->last_sr_rx_us = now_us;
            }
        }
        off += pkt_bytes;
    }
}

static void cli_handle_rtp(tailrtc_client_t *cli, uint8_t *buf, int len, uint64_t now_us)
{
    if (!cli->srtp) return;
    if (tailrtc_srtp_unprotect_rtp(cli->srtp, buf, &len) != 0 || len < 12) return;
    uint8_t pt = (uint8_t)(buf[1] & 0x7Fu);

    tailrtc_mutex_lock(&cli->stats_lock);
    cli->stats.packets_received++;
    cli->stats.bytes_received += (uint64_t)len;
    tailrtc_mutex_unlock(&cli->stats_lock);

    /* Handle RFC 4588 RTX: strip 2-byte OSN header and restore original PT & seq */
    uint8_t restored[1600];
    const uint8_t *rtp_ptr = buf;
    size_t rtp_len = (size_t)len;
    if (cli->rtx_pt != 0 && pt == cli->rtx_pt) {
        uint8_t cc = (uint8_t)(buf[0] & 0x0Fu);
        size_t hdr = 12u + (size_t)cc * 4u;
        if ((buf[0] & 0x10u) != 0) {
            if (hdr + 4u > (size_t)len) return;
            hdr += 4u + (size_t)tailrtc_rd_be16(buf + hdr + 2u) * 4u;
        }
        if (hdr + 2u > (size_t)len || (size_t)len - 2u > sizeof(restored)) return;
        uint16_t osn = tailrtc_rd_be16(buf + hdr);
        memcpy(restored, buf, hdr);
        restored[1] = (uint8_t)((buf[1] & 0x80u) | (cli->video_pt & 0x7Fu));
        tailrtc_wr_be16(restored + 2u, osn);
        tailrtc_wr_be32(restored + 8u, cli->remote_video_ssrc);
        if ((size_t)len > hdr + 2u) {
            memcpy(restored + hdr, buf + hdr + 2u, (size_t)len - hdr - 2u);
        }
        rtp_ptr = restored;
        rtp_len = (size_t)len - 2u;
        pt = cli->video_pt;
        tailrtc_mutex_lock(&cli->stats_lock);
        cli->stats.rtx_packets_received++;
        tailrtc_mutex_unlock(&cli->stats_lock);
    }

    if (pt == cli->video_pt && cli->depack) {
        uint16_t seq = tailrtc_rd_be16(rtp_ptr + 2u);
        if (!cli->video_has_seq) {
            cli->video_has_seq = 1;
            cli->video_highest_seq = seq;
        } else if ((int16_t)(seq - (uint16_t)cli->video_highest_seq) > 0) {
            if (seq < (uint16_t)cli->video_highest_seq) cli->video_seq_cycles++;
            cli->video_highest_seq = seq;
        }
        uint16_t nack_seqs[32];
        size_t nack_count = 0;
        int need_pli = 0;
        (void)tailrtc_depack_push_rtp(cli->depack, rtp_ptr, rtp_len, now_us,
                                      nack_seqs, 32u, &nack_count, &need_pli);
        if (nack_count > 0) {
            cli_send_rtcp_nack(cli, nack_seqs, nack_count);
            tailrtc_mutex_lock(&cli->stats_lock);
            cli->stats.packets_lost += nack_count;
            tailrtc_mutex_unlock(&cli->stats_lock);
        }
        if (need_pli) {
            cli_send_rtcp_pli(cli);
        }
    } else if (cli->audio_pt != 0 && pt == cli->audio_pt) {
        uint8_t cc = (uint8_t)(rtp_ptr[0] & 0x0Fu);
        size_t hdr = 12u + (size_t)cc * 4u;
        if ((rtp_ptr[0] & 0x10u) != 0) {
            if (hdr + 4u > rtp_len) return;
            hdr += 4u + (size_t)tailrtc_rd_be16(rtp_ptr + hdr + 2u) * 4u;
        }
        if (hdr < rtp_len) {
            uint32_t ts48k = tailrtc_rd_be32(rtp_ptr + 4u);
            tailrtc_mutex_lock(&cli->stats_lock);
            cli->stats.audio_packets_received++;
            tailrtc_mutex_unlock(&cli->stats_lock);
            if (cli->cfg.on_audio_packet) {
                cli->cfg.on_audio_packet(cli->cfg.user_data, rtp_ptr + hdr, rtp_len - hdr, ts48k);
            }
        }
    }
}

static void cli_send_stun_check(tailrtc_client_t *cli, uint64_t now_us)
{
    if (!cli->has_remote_addr) return;
    uint8_t stun_req[256];
    cli->stun_tx.dest = cli->remote_addr;
    cli->stun_tx.sent_us = now_us;
    memcpy(cli->stun_tx.id, cli->stun_tx_id, 12u);
    int n = tailrtc_stun_build_binding_request(
        cli->remote_ufrag, cli->local_ufrag, cli->remote_pwd,
        cli->ice_tie_breaker, cli->stun_tx_id, stun_req, sizeof(stun_req));
    if (n > 0) {
        (void)tailrtc_sendto(cli->sock, stun_req, (size_t)n, 0,
                             (const struct sockaddr *)&cli->remote_addr, cli->remote_addr_len);
    }
}

static void cli_install_dtls_keys(tailrtc_client_t *cli, const tailrtc_srtp_keys_t *keys, uint64_t now_ms)
{
    if (!cli->srtp) {
        cli->srtp = tailrtc_srtp_create(keys);
    }
    atomic_store_explicit(&cli->dtls_connected, 1, memory_order_release);
    if (!cli->sctp) {
        tailrtc_sctp_config_t scfg;
        memset(&scfg, 0, sizeof(scfg));
        scfg.local_port = 5000u;
        scfg.remote_port = 5000u;
        scfg.is_client = 1;
        scfg.cb_ctx = cli;
        scfg.send_cb = cli_sctp_send;
        scfg.on_dc_open = cli_on_dc_open;
        scfg.on_dc_message = cli_on_dc_msg;
        cli->sctp = tailrtc_sctp_create(&scfg);
        if (cli->sctp) {
            tailrtc_sctp_start(cli->sctp, now_ms);
        }
    }
    if (!atomic_exchange_explicit(&cli->connected, 1, memory_order_acq_rel)) {
        if (cli->cfg.on_connected) cli->cfg.on_connected(cli->cfg.user_data);
    }
}

static void cli_io_loop(tailrtc_client_t *cli)
{
    uint64_t last_stun_ms = 0;
    uint64_t last_rr_ms = 0;
    uint64_t last_pli_ms = 0;
    int dtls_started = 0;

    cli_send_stun_check(cli, tailrtc_now_us());
    last_stun_ms = tailrtc_now_ms();

    while (!atomic_load_explicit(&cli->stop_flag, memory_order_acquire)) {
        int readable = 0;
#if defined(_WIN32)
        WSAPOLLFD pfd;
        pfd.fd = cli->sock;
        pfd.events = POLLRDNORM;
        pfd.revents = 0;
        readable = (WSAPoll(&pfd, 1, 5) > 0 && (pfd.revents & POLLRDNORM) != 0);
#else
        struct pollfd pfd;
        pfd.fd = cli->sock;
        pfd.events = POLLIN;
        pfd.revents = 0;
        readable = (poll(&pfd, 1, 5) > 0 && (pfd.revents & POLLIN) != 0);
#endif
        uint64_t now_us = tailrtc_now_us();
        uint64_t now_ms = now_us / 1000ULL;

        if (readable) {
            uint8_t rx[2048];
            for (;;) {
                struct sockaddr_storage from;
                socklen_t from_len = sizeof(from);
                ssize_t n = tailrtc_recvfrom(cli->sock, rx, sizeof(rx), 0,
                                             (struct sockaddr *)&from, &from_len);
                if (n <= 0) break;
                tailrtc_pkt_kind_t kind = tailrtc_demux_packet(rx, (size_t)n);
                if (kind == TAILRTC_PKT_STUN) {
                    uint8_t resp[256];
                    int is_req = 0, use_cand = 0, is_rsp = 0, matched_tx = -1, err_code = 0;
                    int rn = tailrtc_stun_handle_packet(
                        rx, (size_t)n, (const struct sockaddr *)&from,
                        cli->local_ufrag, cli->local_pwd, cli->remote_ufrag, cli->remote_pwd,
                        &cli->stun_tx, 1u, resp, sizeof(resp),
                        &is_req, &use_cand, &is_rsp, &matched_tx, &err_code);
                    if (is_req && rn > 0) {
                        (void)tailrtc_sendto(cli->sock, resp, (size_t)rn, 0,
                                             (const struct sockaddr *)&from, from_len);
                    }
                    if (is_rsp && matched_tx >= 0) {
                        double rtt_ms = (now_us >= cli->stun_tx.sent_us)
                            ? ((double)(now_us - cli->stun_tx.sent_us) / 1000.0) : 0.0;
                        if (rtt_ms > 0.0) {
                            tailrtc_mutex_lock(&cli->stats_lock);
                            cli->stats.rtt_ms = (cli->stats.rtt_ms <= 0.0)
                                ? rtt_ms : (cli->stats.rtt_ms * 0.7 + rtt_ms * 0.3);
                            tailrtc_mutex_unlock(&cli->stats_lock);
                        }
                        if (!atomic_exchange_explicit(&cli->ice_connected, 1, memory_order_acq_rel) && !dtls_started) {
                            dtls_started = 1;
                            if (tailrtc_dtls_start(cli->dtls, cli->remote_is_dtls_passive ? 0 : 1,
                                                   cli->remote_fp, cli_dtls_send, cli) == 0) {
                                tailrtc_srtp_keys_t keys;
                                memset(&keys, 0, sizeof(keys));
                                int dr = tailrtc_dtls_tick(cli->dtls, &keys);
                                if (dr == 1) cli_install_dtls_keys(cli, &keys, now_ms);
                            }
                        }
                    }
                } else if (kind == TAILRTC_PKT_DTLS) {
                    if (dtls_started && cli->dtls) {
                        tailrtc_srtp_keys_t keys;
                        memset(&keys, 0, sizeof(keys));
                        int r = tailrtc_dtls_feed_packet(cli->dtls, rx, (size_t)n, &keys);
                        if (r == 1 && !atomic_load_explicit(&cli->dtls_connected, memory_order_acquire)) {
                            cli_install_dtls_keys(cli, &keys, now_ms);
                        }
                        if (tailrtc_dtls_is_connected(cli->dtls)) {
                            uint8_t app[2048];
                            for (;;) {
                                int an = tailrtc_dtls_read_app_data(cli->dtls, app, sizeof(app));
                                if (an <= 0) break;
                                if (cli->sctp) {
                                    (void)tailrtc_sctp_feed_packet(cli->sctp, app, (size_t)an, now_ms);
                                }
                            }
                        }
                    }
                } else if (kind == TAILRTC_PKT_RTP) {
                    cli_handle_rtp(cli, rx, (int)n, now_us);
                } else if (kind == TAILRTC_PKT_RTCP) {
                    cli_handle_rtcp(cli, rx, (int)n, now_us);
                }
            }
        }

        if (dtls_started && cli->dtls && !atomic_load_explicit(&cli->dtls_connected, memory_order_acquire)) {
            tailrtc_srtp_keys_t keys;
            memset(&keys, 0, sizeof(keys));
            int r = tailrtc_dtls_tick(cli->dtls, &keys);
            if (r == 1) cli_install_dtls_keys(cli, &keys, now_ms);
        }
        if (cli->dtls && tailrtc_dtls_is_connected(cli->dtls)) {
            (void)tailrtc_dtls_flush_tx(cli->dtls);
        }
        if (cli->sctp) {
            tailrtc_sctp_tick(cli->sctp, now_ms);
            if (tailrtc_sctp_is_established(cli->sctp)) {
                atomic_store_explicit(&cli->sctp_connected, 1, memory_order_release);
                if (!cli->dcep_sent) {
                    cli->dcep_sent = 1;
                    cli_send_dcep_open(cli, 0u, "input", 1, now_ms);
                    cli_send_dcep_open(cli, 2u, "mouse", 0, now_ms);
                }
            }
        }

        if (cli->depack) {
            int need_pli = 0;
            tailrtc_depack_flush_timeout(cli->depack, now_us, &need_pli);
            if (need_pli) atomic_store_explicit(&cli->want_pli, 1, memory_order_release);
        }

        if (atomic_load_explicit(&cli->want_pli, memory_order_acquire) && now_ms - last_pli_ms >= 200ULL) {
            atomic_store_explicit(&cli->want_pli, 0, memory_order_release);
            last_pli_ms = now_ms;
            cli_send_rtcp_pli(cli);
        }

        uint64_t stun_interval = atomic_load_explicit(&cli->ice_connected, memory_order_acquire) ? 2000ULL : 100ULL;
        if (now_ms - last_stun_ms >= stun_interval) {
            last_stun_ms = now_ms;
            cli_send_stun_check(cli, now_us);
        }

        if (atomic_load_explicit(&cli->dtls_connected, memory_order_acquire) && now_ms - last_rr_ms >= 1000ULL) {
            last_rr_ms = now_ms;
            cli_send_rtcp_rr(cli, now_us);
        }
    }

    if (atomic_exchange_explicit(&cli->connected, 0, memory_order_acq_rel)) {
        if (cli->cfg.on_disconnected) cli->cfg.on_disconnected(cli->cfg.user_data);
    }
}

#if defined(_WIN32)
static unsigned __stdcall cli_io_thread_entry(void *arg)
{
    cli_io_loop((tailrtc_client_t *)arg);
    return 0;
}
#else
static void *cli_io_thread_entry(void *arg)
{
    cli_io_loop((tailrtc_client_t *)arg);
    return NULL;
}
#endif

tailrtc_client_t *tailrtc_client_create(const tailrtc_client_config_t *config)
{
    if (!config) return NULL;
#if defined(_WIN32)
    tailrtc_once(&g_cli_wsa_once, cli_wsa_init);
#endif
    (void)tailrtc_srtp_global_init();

    tailrtc_client_t *cli = (tailrtc_client_t *)calloc(1, sizeof(*cli));
    if (!cli) return NULL;
    cli->cfg = *config;
    cli->sock = TAILRTC_INVALID_SOCK;
    cli->video_pt = config->prefer_h265 ? 96u : 104u;
    cli->rtx_pt = config->prefer_h265 ? 97u : 105u;
    cli->audio_pt = config->enable_audio ? 111u : 0u;
    cli->negotiated_codec = config->prefer_h265 ? TAILRTC_CODEC_H265 : TAILRTC_CODEC_H264;
    tailrtc_mutex_init(&cli->stats_lock);

    if (rand_alnum_cli(cli->local_ufrag, 8u) != 0 ||
        rand_alnum_cli(cli->local_pwd, 24u) != 0 ||
        tailrtc_random_bytes((uint8_t *)&cli->ice_tie_breaker, sizeof(cli->ice_tie_breaker)) != 0 ||
        tailrtc_random_bytes((uint8_t *)&cli->local_ssrc, sizeof(cli->local_ssrc)) != 0 ||
        tailrtc_random_bytes(cli->stun_tx_id, sizeof(cli->stun_tx_id)) != 0) {
        tailrtc_client_destroy(cli);
        return NULL;
    }
    if (cli->local_ssrc == 0u) cli->local_ssrc = 0x54524377u;

    cli->dtls = tailrtc_dtls_create();
    if (!cli->dtls) {
        tailrtc_client_destroy(cli);
        return NULL;
    }
    cli->depack = tailrtc_depack_create(cli->negotiated_codec, on_depack_frame, cli);
    if (!cli->depack) {
        tailrtc_client_destroy(cli);
        return NULL;
    }

    cli->sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (!tailrtc_sock_is_valid(cli->sock)) {
        tailrtc_client_destroy(cli);
        return NULL;
    }
    set_cli_nonblock(cli->sock);

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = 0;
    if (bind(cli->sock, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        tailrtc_client_destroy(cli);
        return NULL;
    }
    socklen_t alen = sizeof(addr);
    if (getsockname(cli->sock, (struct sockaddr *)&addr, &alen) == 0) {
        cli->local_port = ntohs(addr.sin_port);
    }

    int rcvbuf = 2 * 1024 * 1024;
    (void)tailrtc_setsockopt(cli->sock, SOL_SOCKET, SO_RCVBUF, &rcvbuf, sizeof(rcvbuf));

    return cli;
}

void tailrtc_client_destroy(tailrtc_client_t *cli)
{
    if (!cli) return;
    atomic_store_explicit(&cli->stop_flag, 1, memory_order_release);
    if (cli->io_started) {
#if defined(_WIN32)
        WaitForSingleObject(cli->io_thread, INFINITE);
        CloseHandle(cli->io_thread);
#else
        pthread_join(cli->io_thread, NULL);
#endif
        cli->io_started = 0;
    }
    if (cli->sctp) { tailrtc_sctp_destroy(cli->sctp); cli->sctp = NULL; }
    if (cli->srtp) { tailrtc_srtp_destroy(cli->srtp); cli->srtp = NULL; }
    if (cli->dtls) { tailrtc_dtls_destroy(cli->dtls); cli->dtls = NULL; }
    if (cli->depack) { tailrtc_depack_destroy(cli->depack); cli->depack = NULL; }
    if (tailrtc_sock_is_valid(cli->sock)) {
        tailrtc_sock_close(cli->sock);
        cli->sock = TAILRTC_INVALID_SOCK;
    }
    tailrtc_mutex_destroy(&cli->stats_lock);
    free(cli);
}

int tailrtc_client_create_offer(tailrtc_client_t *cli,
                                const char *local_ip,
                                char *offer_buf,
                                size_t offer_cap)
{
    if (!cli || !offer_buf || offer_cap < 1024u) return -1;
    const char *ip = (local_ip && local_ip[0] != '\0') ? local_ip : "0.0.0.0";
    const char *fp = tailrtc_dtls_fingerprint(cli->dtls);
    if (!fp || fp[0] == '\0') return -1;

    int pos = 0;
    int n = snprintf(offer_buf + pos, offer_cap - (size_t)pos,
        "v=0\r\n"
        "o=- 4242424242 2 IN IP4 %s\r\n"
        "s=-\r\n"
        "t=0 0\r\n"
        "a=group:BUNDLE 0%s 2\r\n"
        "m=video %u UDP/TLS/RTP/SAVPF %s\r\n"
        "c=IN IP4 %s\r\n"
        "a=rtcp-mux\r\n"
        "a=ice-ufrag:%s\r\n"
        "a=ice-pwd:%s\r\n"
        "a=ice-options:trickle\r\n"
        "a=fingerprint:sha-256 %s\r\n"
        "a=setup:actpass\r\n"
        "a=mid:0\r\n"
        "a=recvonly\r\n"
        "a=extmap:3 http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01\r\n"
        "a=extmap:5 http://www.webrtc.org/experiments/rtp-hdrext/playout-delay\r\n",
        ip,
        cli->cfg.enable_audio ? " 1" : "",
        (unsigned)cli->local_port,
        cli->cfg.prefer_h265 ? "96 97 104 105" : "104 105",
        ip, cli->local_ufrag, cli->local_pwd, fp);
    if (n < 0 || (size_t)n >= offer_cap) return -1;
    pos += n;

    if (cli->cfg.prefer_h265) {
        n = snprintf(offer_buf + pos, offer_cap - (size_t)pos,
            "a=rtpmap:96 H265/90000\r\n"
            "a=rtcp-fb:96 nack\r\n"
            "a=rtcp-fb:96 nack pli\r\n"
            "a=rtcp-fb:96 ccm fir\r\n"
            "a=rtcp-fb:96 transport-cc\r\n"
            "a=fmtp:96 profile-id=1;level-id=153;tier-flag=0\r\n"
            "a=rtpmap:97 rtx/90000\r\n"
            "a=fmtp:97 apt=96\r\n");
        if (n < 0 || (size_t)(pos + n) >= offer_cap) return -1;
        pos += n;
    }

    n = snprintf(offer_buf + pos, offer_cap - (size_t)pos,
        "a=rtpmap:104 H264/90000\r\n"
        "a=rtcp-fb:104 nack\r\n"
        "a=rtcp-fb:104 nack pli\r\n"
        "a=rtcp-fb:104 ccm fir\r\n"
        "a=rtcp-fb:104 transport-cc\r\n"
        "a=fmtp:104 level-asymmetry-allowed=1;packetization-mode=1;profile-level-id=640033\r\n"
        "a=rtpmap:105 rtx/90000\r\n"
        "a=fmtp:105 apt=104\r\n"
        "a=candidate:1 1 udp 2122260223 %s %u typ host generation 0\r\n"
        "a=end-of-candidates\r\n",
        ip, (unsigned)cli->local_port);
    if (n < 0 || (size_t)(pos + n) >= offer_cap) return -1;
    pos += n;

    if (cli->cfg.enable_audio) {
        n = snprintf(offer_buf + pos, offer_cap - (size_t)pos,
            "m=audio 9 UDP/TLS/RTP/SAVPF 111\r\n"
            "c=IN IP4 %s\r\n"
            "a=rtcp-mux\r\n"
            "a=ice-ufrag:%s\r\n"
            "a=ice-pwd:%s\r\n"
            "a=fingerprint:sha-256 %s\r\n"
            "a=setup:actpass\r\n"
            "a=mid:1\r\n"
            "a=recvonly\r\n"
            "a=rtpmap:111 opus/48000/2\r\n"
            "a=fmtp:111 minptime=10;useinbandfec=1;stereo=1;sprop-stereo=1\r\n",
            ip, cli->local_ufrag, cli->local_pwd, fp);
        if (n < 0 || (size_t)(pos + n) >= offer_cap) return -1;
        pos += n;
    }

    n = snprintf(offer_buf + pos, offer_cap - (size_t)pos,
        "m=application 9 UDP/DTLS/SCTP webrtc-datachannel\r\n"
        "c=IN IP4 %s\r\n"
        "a=ice-ufrag:%s\r\n"
        "a=ice-pwd:%s\r\n"
        "a=fingerprint:sha-256 %s\r\n"
        "a=setup:actpass\r\n"
        "a=mid:2\r\n"
        "a=sctp-port:5000\r\n"
        "a=max-message-size:262144\r\n",
        ip, cli->local_ufrag, cli->local_pwd, fp);
    if (n < 0 || (size_t)(pos + n) >= offer_cap) return -1;
    return 0;
}

static void parse_answer_line(tailrtc_client_t *cli, const char *line, const char **cur_section)
{
    if (strncmp(line, "m=video ", 8) == 0) {
        *cur_section = "video";
        unsigned port = 0;
        char proto[32] = {0};
        unsigned pt = 0;
        if (sscanf(line + 8, "%u %31s %u", &port, proto, &pt) >= 3 && pt > 0 && pt < 128) {
            cli->video_pt = (uint8_t)pt;
        }
    } else if (strncmp(line, "m=audio ", 8) == 0) {
        *cur_section = "audio";
        unsigned port = 0;
        char proto[32] = {0};
        unsigned pt = 0;
        if (sscanf(line + 8, "%u %31s %u", &port, proto, &pt) >= 3 && port > 0 && pt > 0 && pt < 128) {
            cli->audio_pt = (uint8_t)pt;
        }
    } else if (strncmp(line, "m=", 2) == 0) {
        *cur_section = "other";
    } else if (strncmp(line, "a=ice-ufrag:", 12) == 0 && cli->remote_ufrag[0] == '\0') {
        snprintf(cli->remote_ufrag, sizeof(cli->remote_ufrag), "%.*s",
                 (int)(sizeof(cli->remote_ufrag) - 1), line + 12);
    } else if (strncmp(line, "a=ice-pwd:", 10) == 0 && cli->remote_pwd[0] == '\0') {
        snprintf(cli->remote_pwd, sizeof(cli->remote_pwd), "%.*s",
                 (int)(sizeof(cli->remote_pwd) - 1), line + 10);
    } else if (strncmp(line, "a=fingerprint:sha-256 ", 22) == 0 && cli->remote_fp[0] == '\0') {
        snprintf(cli->remote_fp, sizeof(cli->remote_fp), "%.*s",
                 (int)(sizeof(cli->remote_fp) - 1), line + 22);
    } else if (strcmp(line, "a=setup:passive") == 0) {
        cli->remote_is_dtls_passive = 1;
    } else if (strcmp(line, "a=setup:active") == 0) {
        cli->remote_is_dtls_passive = 0;
    } else if (strncmp(line, "a=rtpmap:", 9) == 0 && strcmp(*cur_section, "video") == 0) {
        unsigned pt = 0;
        char codec[32] = {0};
        if (sscanf(line + 9, "%u %31[^/]", &pt, codec) == 2) {
            if (pt == cli->video_pt) {
                if (strncasecmp(codec, "H265", 4) == 0 || strncasecmp(codec, "HEVC", 4) == 0) {
                    cli->negotiated_codec = TAILRTC_CODEC_H265;
                } else {
                    cli->negotiated_codec = TAILRTC_CODEC_H264;
                }
            } else if (strcasecmp(codec, "rtx") == 0) {
                cli->rtx_pt = (uint8_t)pt;
            }
        }
    } else if (strncmp(line, "a=ssrc-group:FID ", 17) == 0 && strcmp(*cur_section, "video") == 0) {
        unsigned s1 = 0, s2 = 0;
        if (sscanf(line + 17, "%u %u", &s1, &s2) == 2) {
            cli->remote_video_ssrc = s1;
            cli->remote_rtx_ssrc = s2;
        }
    } else if (strncmp(line, "a=ssrc:", 7) == 0) {
        unsigned s = 0;
        if (sscanf(line + 7, "%u", &s) == 1 && s != 0) {
            if (strcmp(*cur_section, "video") == 0 && cli->remote_video_ssrc == 0) {
                cli->remote_video_ssrc = s;
            } else if (strcmp(*cur_section, "audio") == 0 && cli->remote_audio_ssrc == 0) {
                cli->remote_audio_ssrc = s;
            }
        }
    } else if (strncmp(line, "a=candidate:", 12) == 0 && !cli->has_remote_addr) {
        char f[64], tr[16], ip[64], tk[16], ct[32];
        unsigned comp = 0, prio = 0, port = 0;
        if (sscanf(line + 12, "%63s %u %15s %u %63s %u %15s %31s", f, &comp, tr, &prio, ip, &port, tk, ct) >= 8 &&
            comp == 1 && strcasecmp(tr, "udp") == 0 && port > 0 && port <= 65535) {
            struct sockaddr_in sa4;
            memset(&sa4, 0, sizeof(sa4));
            if (inet_pton(AF_INET, ip, &sa4.sin_addr) == 1) {
                sa4.sin_family = AF_INET;
                sa4.sin_port = htons((uint16_t)port);
                memcpy(&cli->remote_addr, &sa4, sizeof(sa4));
                cli->remote_addr_len = (socklen_t)sizeof(sa4);
                cli->has_remote_addr = 1;
            }
        }
    }
}

int tailrtc_client_set_answer(tailrtc_client_t *cli, const char *answer_sdp)
{
    if (!cli || !answer_sdp || cli->io_started) return -1;
    cli->remote_is_dtls_passive = 1; /* host defaults to passive DTLS server */
    const char *cur_section = "";
    const char *p = answer_sdp;
    char line[512];
    while (*p) {
        size_t len = 0;
        while (*p && *p != '\r' && *p != '\n') {
            if (len + 1u < sizeof(line)) line[len++] = *p;
            p++;
        }
        line[len] = '\0';
        if (len > 0) parse_answer_line(cli, line, &cur_section);
        while (*p == '\r' || *p == '\n') p++;
    }

    if (!cli->has_remote_addr || cli->remote_ufrag[0] == '\0' ||
        cli->remote_pwd[0] == '\0' || cli->remote_fp[0] == '\0') {
        return -2;
    }

    if (cli->cfg.tailscale_only && !tailrtc_is_tailscale_sockaddr(&cli->remote_addr)) {
        return -3;
    }

    if (cli->depack) {
        tailrtc_depack_set_codec(cli->depack, cli->negotiated_codec);
    }
    tailrtc_mutex_lock(&cli->stats_lock);
    cli->stats.negotiated_codec = cli->negotiated_codec;
    cli->stats.negotiated_video_pt = cli->video_pt;
    cli->stats.negotiated_rtx_pt = cli->rtx_pt;
    cli->stats.negotiated_audio_pt = cli->audio_pt;
    tailrtc_mutex_unlock(&cli->stats_lock);

    atomic_store_explicit(&cli->stop_flag, 0, memory_order_release);
#if defined(_WIN32)
    uintptr_t th = _beginthreadex(NULL, 0, cli_io_thread_entry, cli, 0, NULL);
    if (!th) return -4;
    cli->io_thread = (HANDLE)th;
#else
    if (pthread_create(&cli->io_thread, NULL, cli_io_thread_entry, cli) != 0) return -4;
#endif
    cli->io_started = 1;
    return 0;
}

int tailrtc_client_send_dc_binary(tailrtc_client_t *cli,
                                  const char *channel_label,
                                  const uint8_t *data,
                                  size_t len)
{
    if (!cli || !cli->sctp || !atomic_load_explicit(&cli->sctp_connected, memory_order_acquire)) return -1;
    uint16_t sid = (channel_label && strcmp(channel_label, "mouse") == 0) ? 2u : 0u;
    return tailrtc_sctp_enqueue_on_stream(cli->sctp, sid, data, len, 1);
}

int tailrtc_client_send_dc_text(tailrtc_client_t *cli,
                                const char *channel_label,
                                const char *utf8,
                                size_t len)
{
    if (!cli || !cli->sctp || !atomic_load_explicit(&cli->sctp_connected, memory_order_acquire)) return -1;
    uint16_t sid = (channel_label && strcmp(channel_label, "mouse") == 0) ? 2u : 0u;
    return tailrtc_sctp_enqueue_on_stream(cli->sctp, sid, (const uint8_t *)utf8, len, 0);
}

void tailrtc_client_request_keyframe(tailrtc_client_t *cli)
{
    if (!cli) return;
    atomic_store_explicit(&cli->want_pli, 1, memory_order_release);
}

void tailrtc_client_get_stats(tailrtc_client_t *cli, tailrtc_client_stats_t *out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!cli) return;
    tailrtc_mutex_lock(&cli->stats_lock);
    *out = cli->stats;
    tailrtc_mutex_unlock(&cli->stats_lock);
    out->connected = atomic_load_explicit(&cli->connected, memory_order_acquire);
    out->ice_connected = atomic_load_explicit(&cli->ice_connected, memory_order_acquire);
    out->dtls_connected = atomic_load_explicit(&cli->dtls_connected, memory_order_acquire);
    out->sctp_connected = atomic_load_explicit(&cli->sctp_connected, memory_order_acquire);
    out->dc_input_open = atomic_load_explicit(&cli->dc_input_open, memory_order_acquire);
    out->dc_mouse_open = atomic_load_explicit(&cli->dc_mouse_open, memory_order_acquire);
}

uint16_t tailrtc_client_local_port(const tailrtc_client_t *cli)
{
    return cli ? cli->local_port : 0u;
}
