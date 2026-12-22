#include "tailrtc_client.h"
#include "tailrtc_internal.h"

#include <stdlib.h>
#include <string.h>

#define DEPACK_REORDER_SLOTS 32u
#define DEPACK_MAX_PKT_SIZE  1500u
#define DEPACK_MAX_AU_SIZE   (4u * 1024u * 1024u)
#define DEPACK_MAX_PS_SIZE   1024u
#define DEPACK_MAX_WAIT_US   25000ULL /* 25ms max reorder wait for low-latency streaming */

static const uint8_t k_start_code[4] = {0x00u, 0x00u, 0x00u, 0x01u};

typedef struct depack_pkt_s {
    int valid;
    uint16_t seq;
    uint32_t ts;
    int marker;
    uint16_t payload_len;
    uint64_t arrival_us;
    uint8_t payload[DEPACK_MAX_PKT_SIZE];
} depack_pkt_t;

struct tailrtc_depack_s {
    tailrtc_video_codec_t codec;
    tailrtc_depack_frame_cb_t cb;
    void *cb_ctx;

    int has_expected_seq;
    uint16_t expected_seq;
    uint16_t highest_seq;
    depack_pkt_t reorder[DEPACK_REORDER_SLOTS];

    /* Access unit assembly buffer (Annex-B) */
    uint8_t *au_buf;
    size_t au_cap;
    size_t au_len;
    uint32_t au_ts;
    int au_started;
    int au_keyframe;
    int au_corrupt;
    uint64_t au_first_us;

    /* Fragmentation state (FU-A / HEVC FU) */
    int fu_active;
    uint8_t fu_hdr[2];
    size_t fu_hdr_len;
    size_t fu_start_off;

    /* Cached parameter sets to prepend before IDR if missing */
    uint8_t vps[DEPACK_MAX_PS_SIZE];
    size_t vps_len;
    uint8_t sps[DEPACK_MAX_PS_SIZE];
    size_t sps_len;
    uint8_t pps[DEPACK_MAX_PS_SIZE];
    size_t pps_len;

    int au_has_vps;
    int au_has_sps;
    int au_has_pps;
};

static int seq_gt(uint16_t a, uint16_t b)
{
    return ((int16_t)(a - b)) > 0;
}

static int ensure_au_cap(tailrtc_depack_t *dp, size_t need)
{
    if (need > DEPACK_MAX_AU_SIZE) {
        dp->au_corrupt = 1;
        return -1;
    }
    if (need <= dp->au_cap) {
        return 0;
    }
    size_t new_cap = dp->au_cap ? dp->au_cap : 262144u;
    while (new_cap < need) {
        if (new_cap >= DEPACK_MAX_AU_SIZE) {
            new_cap = DEPACK_MAX_AU_SIZE;
            break;
        }
        new_cap *= 2u;
    }
    uint8_t *nb = (uint8_t *)realloc(dp->au_buf, new_cap);
    if (!nb) {
        dp->au_corrupt = 1;
        return -1;
    }
    dp->au_buf = nb;
    dp->au_cap = new_cap;
    return 0;
}

static void cache_ps(uint8_t *dst, size_t *dst_len, const uint8_t *src, size_t len)
{
    if (len > 0 && len <= DEPACK_MAX_PS_SIZE) {
        memcpy(dst, src, len);
        *dst_len = len;
    }
}

static void reset_au(tailrtc_depack_t *dp)
{
    dp->au_len = 0;
    dp->au_started = 0;
    dp->au_keyframe = 0;
    dp->au_corrupt = 0;
    dp->au_has_vps = 0;
    dp->au_has_sps = 0;
    dp->au_has_pps = 0;
    dp->fu_active = 0;
    dp->fu_hdr_len = 0;
    dp->fu_start_off = 0;
}

static void emit_au(tailrtc_depack_t *dp, uint64_t arrival_us, int *out_need_pli)
{
    if (!dp->au_started || dp->au_len == 0) {
        reset_au(dp);
        return;
    }
    if (dp->au_corrupt) {
        if (out_need_pli) *out_need_pli = 1;
        reset_au(dp);
        return;
    }

    /* Prepend cached VPS/SPS/PPS before keyframes if not already present in the AU */
    int need_vps = (dp->codec == TAILRTC_CODEC_H265 && dp->au_keyframe && !dp->au_has_vps && dp->vps_len > 0);
    int need_sps = (dp->au_keyframe && !dp->au_has_sps && dp->sps_len > 0);
    int need_pps = (dp->au_keyframe && !dp->au_has_pps && dp->pps_len > 0);
    if (need_vps || need_sps || need_pps) {
        size_t prefix = (need_vps ? (4u + dp->vps_len) : 0u) +
                        (need_sps ? (4u + dp->sps_len) : 0u) +
                        (need_pps ? (4u + dp->pps_len) : 0u);
        if (ensure_au_cap(dp, dp->au_len + prefix) == 0) {
            memmove(dp->au_buf + prefix, dp->au_buf, dp->au_len);
            size_t off = 0;
            if (need_vps) {
                memcpy(dp->au_buf + off, k_start_code, 4); off += 4;
                memcpy(dp->au_buf + off, dp->vps, dp->vps_len); off += dp->vps_len;
            }
            if (need_sps) {
                memcpy(dp->au_buf + off, k_start_code, 4); off += 4;
                memcpy(dp->au_buf + off, dp->sps, dp->sps_len); off += dp->sps_len;
            }
            if (need_pps) {
                memcpy(dp->au_buf + off, k_start_code, 4); off += 4;
                memcpy(dp->au_buf + off, dp->pps, dp->pps_len); off += dp->pps_len;
            }
            dp->au_len += prefix;
        }
    }

    if (dp->cb) {
        dp->cb(dp->cb_ctx, dp->codec, dp->au_buf, dp->au_len, dp->au_ts, dp->au_keyframe, arrival_us);
    }
    reset_au(dp);
}

static void inspect_and_append_nal(tailrtc_depack_t *dp, const uint8_t *nal, size_t len)
{
    if (!nal || len == 0) return;
    if (dp->codec == TAILRTC_CODEC_H264) {
        uint8_t ntype = (uint8_t)(nal[0] & 0x1Fu);
        if (ntype == 5u) dp->au_keyframe = 1;
        else if (ntype == 7u) { dp->au_has_sps = 1; cache_ps(dp->sps, &dp->sps_len, nal, len); }
        else if (ntype == 8u) { dp->au_has_pps = 1; cache_ps(dp->pps, &dp->pps_len, nal, len); }
    } else {
        uint8_t ntype = (uint8_t)((nal[0] >> 1) & 0x3Fu);
        if (ntype >= 16u && ntype <= 21u) dp->au_keyframe = 1; /* BLA/IDR/CRA */
        else if (ntype == 32u) { dp->au_has_vps = 1; cache_ps(dp->vps, &dp->vps_len, nal, len); }
        else if (ntype == 33u) { dp->au_has_sps = 1; cache_ps(dp->sps, &dp->sps_len, nal, len); }
        else if (ntype == 34u) { dp->au_has_pps = 1; cache_ps(dp->pps, &dp->pps_len, nal, len); }
    }
    if (ensure_au_cap(dp, dp->au_len + 4u + len) == 0) {
        memcpy(dp->au_buf + dp->au_len, k_start_code, 4u);
        dp->au_len += 4u;
        memcpy(dp->au_buf + dp->au_len, nal, len);
        dp->au_len += len;
    }
}

static void process_h264_payload(tailrtc_depack_t *dp, const uint8_t *p, size_t len)
{
    if (len < 1u) return;
    uint8_t ntype = (uint8_t)(p[0] & 0x1Fu);
    if (ntype >= 1u && ntype <= 23u) {
        dp->fu_active = 0;
        inspect_and_append_nal(dp, p, len);
    } else if (ntype == 24u) {
        /* STAP-A */
        dp->fu_active = 0;
        size_t off = 1u;
        while (off + 2u <= len) {
            uint16_t nlen = tailrtc_rd_be16(p + off);
            off += 2u;
            if (nlen == 0u || off + nlen > len) break;
            inspect_and_append_nal(dp, p + off, nlen);
            off += nlen;
        }
    } else if (ntype == 28u && len >= 2u) {
        /* FU-A */
        uint8_t fu_ind = p[0];
        uint8_t fu_hdr = p[1];
        int start_bit = (fu_hdr & 0x80u) != 0;
        int end_bit = (fu_hdr & 0x40u) != 0;
        uint8_t nal_hdr = (uint8_t)((fu_ind & 0xE0u) | (fu_hdr & 0x1Fu));
        const uint8_t *frag = p + 2u;
        size_t frag_len = len - 2u;
        if (start_bit) {
            dp->fu_active = 1;
            dp->fu_start_off = dp->au_len;
            if (ensure_au_cap(dp, dp->au_len + 5u + frag_len) == 0) {
                memcpy(dp->au_buf + dp->au_len, k_start_code, 4u);
                dp->au_len += 4u;
                dp->au_buf[dp->au_len++] = nal_hdr;
                if (frag_len > 0) {
                    memcpy(dp->au_buf + dp->au_len, frag, frag_len);
                    dp->au_len += frag_len;
                }
            }
            uint8_t orig_type = (uint8_t)(nal_hdr & 0x1Fu);
            if (orig_type == 5u) dp->au_keyframe = 1;
        } else if (dp->fu_active) {
            if (ensure_au_cap(dp, dp->au_len + frag_len) == 0 && frag_len > 0) {
                memcpy(dp->au_buf + dp->au_len, frag, frag_len);
                dp->au_len += frag_len;
            }
        } else {
            dp->au_corrupt = 1;
        }
        if (end_bit && dp->fu_active) {
            uint8_t orig_type = (uint8_t)(nal_hdr & 0x1Fu);
            size_t full_off = dp->fu_start_off + 4u;
            if (full_off < dp->au_len) {
                if (orig_type == 7u) {
                    dp->au_has_sps = 1;
                    cache_ps(dp->sps, &dp->sps_len, dp->au_buf + full_off, dp->au_len - full_off);
                } else if (orig_type == 8u) {
                    dp->au_has_pps = 1;
                    cache_ps(dp->pps, &dp->pps_len, dp->au_buf + full_off, dp->au_len - full_off);
                }
            }
            dp->fu_active = 0;
        }
    }
}

static void process_h265_payload(tailrtc_depack_t *dp, const uint8_t *p, size_t len)
{
    if (len < 2u) return;
    uint8_t ntype = (uint8_t)((p[0] >> 1) & 0x3Fu);
    if (ntype <= 47u) {
        dp->fu_active = 0;
        inspect_and_append_nal(dp, p, len);
    } else if (ntype == 48u) {
        /* AP (Aggregation Packet) */
        dp->fu_active = 0;
        size_t off = 2u;
        while (off + 2u <= len) {
            uint16_t nlen = tailrtc_rd_be16(p + off);
            off += 2u;
            if (nlen == 0u || off + nlen > len) break;
            inspect_and_append_nal(dp, p + off, nlen);
            off += nlen;
        }
    } else if (ntype == 49u && len >= 3u) {
        /* FU (Fragmentation Unit) */
        uint8_t fu_hdr = p[2];
        int start_bit = (fu_hdr & 0x80u) != 0;
        int end_bit = (fu_hdr & 0x40u) != 0;
        uint8_t orig_type = (uint8_t)(fu_hdr & 0x3Fu);
        uint8_t h0 = (uint8_t)((p[0] & 0x81u) | (orig_type << 1));
        uint8_t h1 = p[1];
        const uint8_t *frag = p + 3u;
        size_t frag_len = len - 3u;
        if (start_bit) {
            dp->fu_active = 1;
            dp->fu_start_off = dp->au_len;
            if (ensure_au_cap(dp, dp->au_len + 6u + frag_len) == 0) {
                memcpy(dp->au_buf + dp->au_len, k_start_code, 4u);
                dp->au_len += 4u;
                dp->au_buf[dp->au_len++] = h0;
                dp->au_buf[dp->au_len++] = h1;
                if (frag_len > 0) {
                    memcpy(dp->au_buf + dp->au_len, frag, frag_len);
                    dp->au_len += frag_len;
                }
            }
            if (orig_type >= 16u && orig_type <= 21u) dp->au_keyframe = 1;
        } else if (dp->fu_active) {
            if (ensure_au_cap(dp, dp->au_len + frag_len) == 0 && frag_len > 0) {
                memcpy(dp->au_buf + dp->au_len, frag, frag_len);
                dp->au_len += frag_len;
            }
        } else {
            dp->au_corrupt = 1;
        }
        if (end_bit && dp->fu_active) {
            size_t full_off = dp->fu_start_off + 4u;
            if (full_off < dp->au_len) {
                if (orig_type == 32u) {
                    dp->au_has_vps = 1;
                    cache_ps(dp->vps, &dp->vps_len, dp->au_buf + full_off, dp->au_len - full_off);
                } else if (orig_type == 33u) {
                    dp->au_has_sps = 1;
                    cache_ps(dp->sps, &dp->sps_len, dp->au_buf + full_off, dp->au_len - full_off);
                } else if (orig_type == 34u) {
                    dp->au_has_pps = 1;
                    cache_ps(dp->pps, &dp->pps_len, dp->au_buf + full_off, dp->au_len - full_off);
                }
            }
            dp->fu_active = 0;
        }
    }
}

static void consume_in_order(tailrtc_depack_t *dp, const depack_pkt_t *pkt, int *out_need_pli)
{
    if (dp->au_started && pkt->ts != dp->au_ts) {
        emit_au(dp, pkt->arrival_us, out_need_pli);
    }
    if (!dp->au_started) {
        dp->au_started = 1;
        dp->au_ts = pkt->ts;
        dp->au_first_us = pkt->arrival_us;
    }
    if (dp->codec == TAILRTC_CODEC_H264) {
        process_h264_payload(dp, pkt->payload, pkt->payload_len);
    } else {
        process_h265_payload(dp, pkt->payload, pkt->payload_len);
    }
    if (pkt->marker) {
        emit_au(dp, pkt->arrival_us, out_need_pli);
    }
}

static void drain_ready(tailrtc_depack_t *dp, int *out_need_pli)
{
    while (dp->has_expected_seq) {
        depack_pkt_t *slot = &dp->reorder[dp->expected_seq & (DEPACK_REORDER_SLOTS - 1u)];
        if (!slot->valid || slot->seq != dp->expected_seq) {
            break;
        }
        depack_pkt_t copy = *slot;
        slot->valid = 0;
        dp->expected_seq = (uint16_t)(dp->expected_seq + 1u);
        consume_in_order(dp, &copy, out_need_pli);
    }
}

tailrtc_depack_t *tailrtc_depack_create(tailrtc_video_codec_t codec,
                                        tailrtc_depack_frame_cb_t cb,
                                        void *ctx)
{
    tailrtc_depack_t *dp = (tailrtc_depack_t *)calloc(1, sizeof(*dp));
    if (!dp) return NULL;
    dp->codec = codec;
    dp->cb = cb;
    dp->cb_ctx = ctx;
    dp->au_cap = 262144u;
    dp->au_buf = (uint8_t *)malloc(dp->au_cap);
    if (!dp->au_buf) {
        free(dp);
        return NULL;
    }
    return dp;
}

void tailrtc_depack_destroy(tailrtc_depack_t *dp)
{
    if (!dp) return;
    free(dp->au_buf);
    free(dp);
}

void tailrtc_depack_set_codec(tailrtc_depack_t *dp, tailrtc_video_codec_t codec)
{
    if (!dp) return;
    dp->codec = codec;
    reset_au(dp);
}

static int parse_rtp_header(const uint8_t *buf, size_t len, uint16_t *out_seq, uint32_t *out_ts,
                            int *out_marker, size_t *out_hdr_len, size_t *out_pay_len)
{
    if (len < 12u || (buf[0] >> 6) != 2u) return -1;
    uint8_t cc = (uint8_t)(buf[0] & 0x0Fu);
    int has_ext = (buf[0] & 0x10u) != 0;
    int has_pad = (buf[0] & 0x20u) != 0;
    size_t hdr = 12u + (size_t)cc * 4u;
    if (hdr > len) return -1;
    if (has_ext) {
        if (hdr + 4u > len) return -1;
        uint16_t ext_words = tailrtc_rd_be16(buf + hdr + 2u);
        hdr += 4u + (size_t)ext_words * 4u;
        if (hdr > len) return -1;
    }
    size_t end = len;
    if (has_pad) {
        uint8_t pad = buf[len - 1u];
        if (pad == 0u || (size_t)pad > (len - hdr)) return -1;
        end = len - (size_t)pad;
    }
    *out_seq = tailrtc_rd_be16(buf + 2u);
    *out_ts = tailrtc_rd_be32(buf + 4u);
    *out_marker = (buf[1] & 0x80u) != 0;
    *out_hdr_len = hdr;
    *out_pay_len = end - hdr;
    return 0;
}

int tailrtc_depack_push_rtp(tailrtc_depack_t *dp,
                            const uint8_t *rtp_pkt,
                            size_t rtp_len,
                            uint64_t now_us,
                            uint16_t *out_nack_seqs,
                            size_t max_nacks,
                            size_t *out_nack_count,
                            int *out_need_pli)
{
    if (out_nack_count) *out_nack_count = 0;
    if (out_need_pli) *out_need_pli = 0;
    if (!dp || !rtp_pkt) return -1;

    uint16_t seq = 0;
    uint32_t ts = 0;
    int marker = 0;
    size_t hdr_len = 0, pay_len = 0;
    if (parse_rtp_header(rtp_pkt, rtp_len, &seq, &ts, &marker, &hdr_len, &pay_len) != 0) {
        return -1;
    }
    if (pay_len == 0 || pay_len > DEPACK_MAX_PKT_SIZE) {
        return 0;
    }

    if (!dp->has_expected_seq) {
        dp->has_expected_seq = 1;
        dp->expected_seq = seq;
        dp->highest_seq = seq;
    }

    /* Drop duplicates/late packets older than expected_seq */
    if (seq_gt(dp->expected_seq, seq)) {
        return 0;
    }

    uint16_t dist = (uint16_t)(seq - dp->expected_seq);
    if (dist >= DEPACK_REORDER_SLOTS) {
        /* Large gap: mark corrupt, request PLI, jump forward to avoid deadlock */
        if (out_need_pli) *out_need_pli = 1;
        reset_au(dp);
        for (size_t i = 0; i < DEPACK_REORDER_SLOTS; i++) dp->reorder[i].valid = 0;
        dp->expected_seq = seq;
        dp->highest_seq = seq;
    } else if (seq_gt(seq, (uint16_t)(dp->highest_seq + 1u))) {
        /* Emit NACKs for newly detected missing sequence numbers */
        size_t nc = 0;
        uint16_t cur = (uint16_t)(dp->highest_seq + 1u);
        while (seq_gt(seq, cur) && nc < max_nacks) {
            if (out_nack_seqs) out_nack_seqs[nc++] = cur;
            cur = (uint16_t)(cur + 1u);
        }
        if (out_nack_count) *out_nack_count = nc;
    }

    if (seq_gt(seq, dp->highest_seq)) {
        dp->highest_seq = seq;
    }

    depack_pkt_t *slot = &dp->reorder[seq & (DEPACK_REORDER_SLOTS - 1u)];
    slot->valid = 1;
    slot->seq = seq;
    slot->ts = ts;
    slot->marker = marker;
    slot->payload_len = (uint16_t)pay_len;
    slot->arrival_us = now_us;
    memcpy(slot->payload, rtp_pkt + hdr_len, pay_len);

    drain_ready(dp, out_need_pli);
    return 0;
}

void tailrtc_depack_flush_timeout(tailrtc_depack_t *dp, uint64_t now_us, int *out_need_pli)
{
    if (out_need_pli) *out_need_pli = 0;
    if (!dp || !dp->has_expected_seq) return;

    while (seq_gt(dp->highest_seq, dp->expected_seq) || dp->highest_seq == dp->expected_seq) {
        depack_pkt_t *cur = &dp->reorder[dp->expected_seq & (DEPACK_REORDER_SLOTS - 1u)];
        if (cur->valid && cur->seq == dp->expected_seq) {
            drain_ready(dp, out_need_pli);
            continue;
        }
        /* Find oldest buffered packet after expected_seq */
        uint64_t oldest_us = UINT64_MAX;
        int found = 0;
        for (size_t i = 0; i < DEPACK_REORDER_SLOTS; i++) {
            if (dp->reorder[i].valid && seq_gt(dp->reorder[i].seq, dp->expected_seq)) {
                if (dp->reorder[i].arrival_us < oldest_us) {
                    oldest_us = dp->reorder[i].arrival_us;
                    found = 1;
                }
            }
        }
        if (!found || now_us < oldest_us || (now_us - oldest_us) < DEPACK_MAX_WAIT_US) {
            break;
        }
        /* Timed out waiting for missing packet: skip it, flag corruption & ask for PLI */
        dp->au_corrupt = 1;
        if (out_need_pli) *out_need_pli = 1;
        dp->expected_seq = (uint16_t)(dp->expected_seq + 1u);
        drain_ready(dp, out_need_pli);
        if (!found) break;
    }
}
