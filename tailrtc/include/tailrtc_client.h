#ifndef TAILRTC_CLIENT_H
#define TAILRTC_CLIENT_H

#include "tailrtc.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct tailrtc_client_s tailrtc_client_t;

typedef struct tailrtc_client_config_s {
    void *user_data;
    void (*on_connected)(void *user_data);
    void (*on_disconnected)(void *user_data);
    void (*on_video_frame)(void *user_data,
                           tailrtc_video_codec_t codec,
                           const uint8_t *annexb_data,
                           size_t len,
                           uint32_t rtp_ts_90khz,
                           int is_keyframe,
                           uint64_t arrival_us);
    void (*on_audio_packet)(void *user_data,
                            const uint8_t *opus_data,
                            size_t len,
                            uint32_t rtp_ts_48khz);
    void (*on_datachannel_open)(void *user_data, const char *label);
    void (*on_datachannel_message)(void *user_data,
                                   const char *label,
                                   const uint8_t *data,
                                   size_t len,
                                   int is_binary);
    int prefer_h265;
    int enable_audio;
    int tailscale_only;
} tailrtc_client_config_t;

typedef struct tailrtc_client_stats_s {
    int connected;
    int ice_connected;
    int dtls_connected;
    int sctp_connected;
    int dc_input_open;
    int dc_mouse_open;
    tailrtc_video_codec_t negotiated_codec;
    uint8_t negotiated_video_pt;
    uint8_t negotiated_rtx_pt;
    uint8_t negotiated_audio_pt;
    uint64_t packets_received;
    uint64_t bytes_received;
    uint64_t rtx_packets_received;
    uint64_t packets_lost;
    uint64_t frames_received;
    uint64_t keyframes_received;
    uint64_t audio_packets_received;
    uint64_t nacks_sent;
    uint64_t plis_sent;
    uint64_t rtcp_rr_sent;
    double rtt_ms;
} tailrtc_client_stats_t;

tailrtc_client_t *tailrtc_client_create(const tailrtc_client_config_t *config);
void tailrtc_client_destroy(tailrtc_client_t *cli);

/* Generates an SDP Offer containing H.265/H.264/RTX, optional Opus audio, and SCTP DataChannel. */
int tailrtc_client_create_offer(tailrtc_client_t *cli,
                                const char *local_ip,
                                char *offer_buf,
                                size_t offer_cap);

/* Parses the remote host's SDP Answer and starts the ICE/DTLS/SRTP/SCTP I/O thread. */
int tailrtc_client_set_answer(tailrtc_client_t *cli, const char *answer_sdp);

int tailrtc_client_send_dc_binary(tailrtc_client_t *cli,
                                  const char *channel_label,
                                  const uint8_t *data,
                                  size_t len);

int tailrtc_client_send_dc_text(tailrtc_client_t *cli,
                                const char *channel_label,
                                const char *utf8,
                                size_t len);

void tailrtc_client_request_keyframe(tailrtc_client_t *cli);
void tailrtc_client_get_stats(tailrtc_client_t *cli, tailrtc_client_stats_t *out);
uint16_t tailrtc_client_local_port(const tailrtc_client_t *cli);

/* ---- Video RTP depacketizer (internal/testable) ---- */
typedef struct tailrtc_depack_s tailrtc_depack_t;
typedef void (*tailrtc_depack_frame_cb_t)(void *ctx,
                                          tailrtc_video_codec_t codec,
                                          const uint8_t *annexb_data,
                                          size_t len,
                                          uint32_t rtp_ts_90khz,
                                          int is_keyframe,
                                          uint64_t arrival_us);

tailrtc_depack_t *tailrtc_depack_create(tailrtc_video_codec_t codec,
                                        tailrtc_depack_frame_cb_t cb,
                                        void *ctx);
void tailrtc_depack_destroy(tailrtc_depack_t *dp);
void tailrtc_depack_set_codec(tailrtc_depack_t *dp, tailrtc_video_codec_t codec);
int tailrtc_depack_push_rtp(tailrtc_depack_t *dp,
                            const uint8_t *rtp_pkt,
                            size_t rtp_len,
                            uint64_t now_us,
                            uint16_t *out_nack_seqs,
                            size_t max_nacks,
                            size_t *out_nack_count,
                            int *out_need_pli);
void tailrtc_depack_flush_timeout(tailrtc_depack_t *dp, uint64_t now_us, int *out_need_pli);

#ifdef __cplusplus
}
#endif

#endif /* TAILRTC_CLIENT_H */
