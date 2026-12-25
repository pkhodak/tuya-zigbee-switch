// Routing fixes for direct (bound) control on the Telink Zigbee stack.
//
// A press on a switch with a bound target (here: blinds, SONOFF MINI-ZBRBS) goes straight to the target over the
// mesh, without Home Assistant or Zigbee2MQTT, and ideally without the coordinator. Four problems made such presses
// get lost; each part below fixes one:
//
// 1. One-way routes (the root cause). The Zigbee spec (R22 3.6.3.5.2, nwkSymLink TRUE) has a router discard a
//    route request from a sender that isn't in its neighbour table or whose outgoing cost is 0, i.e. whose link
//    status doesn't list us. Telink sets symLink, but its route-request handler (nwkRouteReqCmdHandler in
//    libzb_router.a) only compares the sender's LQI cost with NWK_COST_THRESHOLD_ONEHOP = 7, which every frame
//    passes. So a switch that overhears a target's route request directly takes the target as its next hop, over
//    a link the target doesn't confirm, and the target ignores what is sent that way; the stack never repairs
//    such a route because nothing fails at the radio level. The wrapper below applies the spec's check first.
//    A link status (every 15 s, no retries) is easily lost in a busy network, so a neighbour that confirmed the
//    link within the last 2 minutes still counts. Route replies need no check: one arrives from the device that
//    heard our own request directly, so its arrival already shows the link works both ways.
// 2. Routes that were good and went one-way later (the target stops listing us). Telink never ages routes, so a
//    route guard checks the routes to bound targets once a second and before each command: a route whose next
//    hop doesn't confirm the link is pointed at the coordinator if it confirms the link, otherwise marked
//    inactive so that the stack searches for another path (at most once every 10 s per target).
// 3. Coordinator outages. Every press also sends reports meant only for Home Assistant. With the coordinator off,
//    each of them made the switch search for a route to it, about 3 broadcast searches per press that every
//    router repeats. After a route to the coordinator fails, messages bound only to it are held back for 60 s.
// 4. Cover commands lost at the first hop. Cover commands go out without APS acknowledgement (zigbee_zcl.c);
//    a command the first device on its route never acknowledges is resent at once, at most twice, and only
//    while no newer command to that target has been sent.
//
// Linker: --wrap=nwkRouteReqCmdHandler --wrap=af_dataSend (Makefile).

#pragma pack(push, 1)
#include "tl_common.h"
#include "zb_api.h"
#include "zcl_include.h"
#pragma pack(pop)

#include "telink_size_t_hack.h"

#include "zigbee_routing.h"

// ---- seconds since start-up ---------------------------------------------------------------------------
static u32 rt_uptime_s;
static u32 rt_last_tick;
static u32 rt_tick_rem;   // system ticks not yet counted as a whole second

static void rt_update_uptime(void) {
    // clock_time() wraps every ~268 s, so accumulate deltas; called at least once a second
    u32 now   = clock_time();
    u32 delta = now - rt_last_tick;
    rt_last_tick = now;
    rt_tick_rem += delta;
    while (rt_tick_rem >= CLOCK_16M_SYS_TIMER_CLK_1S) {
        rt_tick_rem -= CLOCK_16M_SYS_TIMER_CLK_1S;
        rt_uptime_s++;
    }
}

// ---- neighbours that confirmed the link lately ---------------------------------------------------------
// Telink clears a neighbour's outgoing cost after 45 s without its link status, or after 3 failed sends in a
// row. A neighbour that confirmed the link within RT_CONF_HOLD_S still counts as a relay (never as the target
// of the route itself: a target that stops listing us must not be sent to directly).
#define RT_CONF_SLOTS     32
#define RT_CONF_HOLD_S    120
static struct {
    u16 addr;
    u32 at_s;   // 0 = empty
} rt_conf[RT_CONF_SLOTS];
static u8 rt_seen_confirmed;   // some neighbour has confirmed the link since start-up

static void rt_conf_mark(u16 addr) {
    u8 slot = 0;
    for (u8 i = 0; i < RT_CONF_SLOTS; i++) {
        if (rt_conf[i].at_s != 0 && rt_conf[i].addr == addr) {
            slot = i;
            break;
        }
        if (rt_conf[i].at_s < rt_conf[slot].at_s) {
            slot = i;   // otherwise reuse the oldest (or an empty) slot
        }
    }
    rt_conf[slot].addr = addr;
    rt_conf[slot].at_s = rt_uptime_s ? rt_uptime_s : 1;
}

static u8 rt_conf_recent(u16 addr) {
    for (u8 i = 0; i < RT_CONF_SLOTS; i++) {
        if (rt_conf[i].at_s != 0 && rt_conf[i].addr == addr) {
            return rt_uptime_s - rt_conf[i].at_s <= RT_CONF_HOLD_S;
        }
    }
    return 0;
}

static void rt_conf_update(void) {
    for (u8 i = 0; i < TL_ZB_NEIGHBOR_TABLE_SIZE; i++) {
        tl_zb_normal_neighbor_entry_t *n = &g_zb_neighborTbl.neighborTbl[i];
        if (!n->used || n->outgoingCost == 0 || n->addrmapIdx >= TL_ZB_NWK_ADDR_MAP_SIZE) {
            continue;
        }
        rt_conf_mark(g_nwkAddrMap.addrMap[n->addrmapIdx].shortAddr);
        rt_seen_confirmed = 1;
    }
}

// ---- the coordinator -----------------------------------------------------------------------------------
// It reaches every device and relays on its own radio firmware, even when Zigbee2MQTT or Home Assistant is down,
// so the route guard prefers it. For routing it counts as confirmed while its latest link status lists us, or
// for RT_CONF_HOLD_S after that like any other relay, unless a send through it has failed since: a dead
// coordinator is noticed after one failed cover command (or when the stack drops it after 3 failed sends).
static u8 rt_coord_failed;   // a send through the coordinator failed since it last confirmed the link

// Its latest link status lists us (quiet mode uses this raw test)
static u8 rt_coord_alive(void) {
    tl_zb_normal_neighbor_entry_t *c = nwk_neTblGetByShortAddr(0x0000);
    return c != NULL && c->outgoingCost != 0;
}

static u8 rt_coord_ok(void) {
    tl_zb_normal_neighbor_entry_t *c = nwk_neTblGetByShortAddr(0x0000);
    if (c == NULL) {
        return 0;
    }
    if (c->outgoingCost != 0) {
        return 1;
    }
    return !rt_coord_failed && c->transFailure == 0 && rt_conf_recent(0x0000);
}

static void rt_coord_track(void) {
    tl_zb_normal_neighbor_entry_t *c = nwk_neTblGetByShortAddr(0x0000);
    if (c != NULL && c->outgoingCost == 0 && c->transFailure != 0) {
        rt_coord_failed = 1;   // the stack gave up on it after failed sends
    } else if (c != NULL && c->outgoingCost != 0 && c->transFailure == 0) {
        rt_coord_failed = 0;   // it confirms the link and its last send went through
    }
}

// ---- route guard ----------------------------------------------------------------------------------------
#define RT_SEARCH_HOLDOFF_S    10   // a route search is a broadcast that every router repeats
#define RT_SEARCH_SLOTS        4

static struct {
    u16 dst;
    u32 at_s;
} rt_search[RT_SEARCH_SLOTS];

// May a route search for dst start now? Records it if so.
static u8 rt_search_allowed(u16 dst) {
    u8 slot = 0;
    for (u8 i = 0; i < RT_SEARCH_SLOTS; i++) {
        if (rt_search[i].dst == dst) {
            if (rt_uptime_s - rt_search[i].at_s < RT_SEARCH_HOLDOFF_S) {
                return 0;
            }
            slot = i;
            break;
        }
        if (rt_search[i].at_s < rt_search[slot].at_s) {
            slot = i;   // the oldest slot is reused
        }
    }
    rt_search[slot].dst  = dst;
    rt_search[slot].at_s = rt_uptime_s;
    return 1;
}

static u8 rt_hop_confirmed(u16 addr, u16 dst) {
    if (addr == 0x0000) {
        return rt_coord_ok();
    }
    tl_zb_normal_neighbor_entry_t *n = nwk_neTblGetByShortAddr(addr);
    if (n != NULL && n->outgoingCost != 0) {
        return 1;
    }
    return addr != dst && rt_conf_recent(addr);   // a relay that confirmed lately; never the target itself
}

static void rt_fix_route(u16 dst) {
    if (dst >= 0xFFF8 || dst == 0x0000) {
        return;
    }
    for (u16 i = 0; i < ROUTING_TABLE_SIZE; i++) {
        nwk_routingTabEntry_t *r = &g_routingTab[i];
        if (r->dstAddr != dst || r->status != NWK_ROUTE_STATE_ACTIVE || rt_hop_confirmed(r->nextHopAddr, dst)) {
            continue;
        }
        if (r->nextHopAddr != 0x0000 && rt_coord_ok()) {
            r->nextHopAddr = 0x0000;
            r->transFail   = 0;
        } else if (rt_search_allowed(dst)) {
            r->status = NWK_ROUTE_STATE_DISCOVERY_INACTIVE;   // the stack searches on the next frame
        }
    }
}

// The routes to the targets of this endpoint's Window Covering bindings (src_ep 0: every endpoint)
static void rt_fix_bound_routes(u8 src_ep) {
    for (u16 i = 0; i < APS_BINDING_TABLE_SIZE; i++) {
        aps_binding_entry_t *b = &g_apsBindingTbl[i];
        if (!b->used || b->clusterId != ZCL_CLUSTER_CLOSURES_WINDOW_COVERING ||
            b->dstAddrMode != APS_LONG_DSTADDR_WITHEP || (src_ep != 0 && b->srcEp != src_ep)) {
            continue;
        }
        // Both out-parameters are written on success
        u16 short_addr = 0xFFFE;
        u16 map_idx    = 0;
        if (tl_zbShortAddrByExtAddr(&short_addr, b->dstExtAddrInfo.extAddr, &map_idx) == TL_RETURN_INVALID) {
            continue;
        }
        rt_fix_route(short_addr);
    }
}

void zigbee_routing_before_cover_cmd(u8 src_ep) {
    rt_fix_bound_routes(src_ep);
}

// ---- symmetric links for route requests -----------------------------------------------------------------
void __real_nwkRouteReqCmdHandler(void *ind, void *hdr, void *cmd);

static u8 rt_any_confirmed(void) {
    for (u8 i = 0; i < TL_ZB_NEIGHBOR_TABLE_SIZE; i++) {
        tl_zb_normal_neighbor_entry_t *n = &g_zb_neighborTbl.neighborTbl[i];
        if (n->used && n->outgoingCost != 0) {
            return 1;
        }
    }
    return 0;
}

static u8 rt_sender_confirmed(const void *ind) {
    // zb_mscp_data_ind_t (packed): srcAddr.addr.shortAddr at offset 12, as Telink's handler reads it
    const u8 *mi     = (const u8 *)ind;
    u16       sender = (u16)(mi[12] | (mi[13] << 8));
    tl_zb_normal_neighbor_entry_t *n = nwk_neTblGetByShortAddr(sender);
    if (n != NULL && n->outgoingCost != 0) {
        return 1;
    }
    if (rt_conf_recent(sender)) {
        return 1;
    }
    // Right after start-up, before any neighbour has confirmed the link, accept everything
    return !rt_seen_confirmed && !rt_any_confirmed();
}

void __wrap_nwkRouteReqCmdHandler(void *ind, void *hdr, void *cmd) {
    if (!rt_sender_confirmed(ind)) {
        zb_buf_free((zb_buf_t *)ind);   // the handler owns the buffer; its own drop path frees it the same way
        return;
    }
    __real_nwkRouteReqCmdHandler(ind, hdr, cmd);
}

// ---- stay quiet towards a coordinator that is gone ------------------------------------------------------
#define RT_COORD_QUIET_S    60
static u32 rt_quiet_until;

u8 __real_af_dataSend(u8 srcEp, epInfo_t *pDstEpInfo, u16 clusterId, u16 cmdPldLen, u8 *cmdPld, u8 *apsCnt);

static u8 rt_coord_quiet(void) {
    if (rt_quiet_until == 0) {
        return 0;
    }
    if (rt_uptime_s >= rt_quiet_until || rt_coord_alive()) {
        rt_quiet_until = 0;   // time is up, or the coordinator confirms our link again
        return 0;
    }
    return 1;
}

static u8 rt_is_coordinator(u8 *ext) {
    u16 short_addr = 0xFFFE;
    u16 map_idx    = 0;
    if (tl_zbShortAddrByExtAddr(&short_addr, ext, &map_idx) != TL_RETURN_INVALID && short_addr == 0x0000) {
        return 1;
    }
    return memcmp(ext, ss_ib.trust_center_address, sizeof(addrExt_t)) == 0;
}

// Every bound target of (src_ep, cluster) is the coordinator (and there is at least one)
static u8 rt_only_coord_bound(u8 src_ep, u16 cluster_id) {
    u8 found = 0;
    for (u16 i = 0; i < APS_BINDING_TABLE_SIZE; i++) {
        aps_binding_entry_t *b = &g_apsBindingTbl[i];
        if (!b->used || b->srcEp != src_ep || b->clusterId != cluster_id) {
            continue;
        }
        if (b->dstAddrMode != APS_LONG_DSTADDR_WITHEP || !rt_is_coordinator(b->dstExtAddrInfo.extAddr)) {
            return 0;
        }
        found = 1;
    }
    return found;
}

u8 __wrap_af_dataSend(u8 srcEp, epInfo_t *pDstEpInfo, u16 clusterId, u16 cmdPldLen, u8 *cmdPld, u8 *apsCnt) {
    if (pDstEpInfo != NULL && pDstEpInfo->dstAddrMode == APS_DSTADDR_EP_NOTPRESETNT && rt_coord_quiet() &&
        rt_only_coord_bound(srcEp, clusterId)) {
        return RET_OK;   // not sent: only the absent coordinator would get it
    }
    return __real_af_dataSend(srcEp, pDstEpInfo, clusterId, cmdPldLen, cmdPld, apsCnt);
}

// ---- quick resend of a cover command lost at the first hop ----------------------------------------------
// Cover commands are sent once, without APS acknowledgement, because the APS retry (1-2 s later) re-ran old
// commands after a newer press. A command that the first device on its route never acknowledged (MAC NO_ACK 0xE9
// or channel busy 0xE1, known within a fraction of a second) is sent again at once if no newer command to that
// target has been sent since: first over the same route (one failure is usually interference), and if that fails
// too, after marking the route inactive so that the stack searches for a fresh one (the next hop may be gone, as
// when the coordinator is switched off). Failures that are reported late (no route) are not resent.
#define RT_CMD_SLOTS     4
#define RT_RESEND_MAX    2
static struct {
    u16 dst;           // short address of the target
    u8  used;
    u8  pending;       // sends to it whose confirm hasn't come back
    u8  src_ep;
    u8  dst_ep;
    u8  cmd;           // last command sent to it
    u8  no_dflt_rsp;
    u8  attempts;      // resends of that command so far
    u8  gen;           // counts sends, so a resend can tell whether a newer command went out meanwhile
    u8  armed;         // a resend is scheduled ...
    u8  armed_gen;     // ... for the command with this gen
} rt_cmd[RT_CMD_SLOTS];
static u8 rt_resend_posted;

static int rt_cmd_find(u16 dst, u8 create) {
    int free_slot = -1;
    for (int i = 0; i < RT_CMD_SLOTS; i++) {
        if (rt_cmd[i].used && rt_cmd[i].dst == dst) {
            return i;
        }
        if (!rt_cmd[i].used && free_slot < 0) {
            free_slot = i;
        }
    }
    if (!create) {
        return -1;
    }
    if (free_slot < 0) {
        free_slot = 0;
    }
    memset(&rt_cmd[free_slot], 0, sizeof(rt_cmd[free_slot]));
    rt_cmd[free_slot].used = 1;
    rt_cmd[free_slot].dst  = dst;
    return free_slot;
}

void zigbee_routing_cover_cmd_sent(u8 zcl_status, u8 src_ep, u8 cmd, u8 no_dflt_rsp) {
    if (zcl_status != ZCL_STA_SUCCESS) {
        return;
    }
    for (u16 i = 0; i < APS_BINDING_TABLE_SIZE; i++) {
        aps_binding_entry_t *b = &g_apsBindingTbl[i];
        if (!b->used || b->srcEp != src_ep || b->clusterId != ZCL_CLUSTER_CLOSURES_WINDOW_COVERING ||
            b->dstAddrMode != APS_LONG_DSTADDR_WITHEP) {
            continue;
        }
        u16 short_addr = 0xFFFE;
        u16 map_idx    = 0;
        if (tl_zbShortAddrByExtAddr(&short_addr, b->dstExtAddrInfo.extAddr, &map_idx) == TL_RETURN_INVALID) {
            continue;
        }
        int k = rt_cmd_find(short_addr, 1);
        if (rt_cmd[k].pending < 0xFF) {
            rt_cmd[k].pending++;
        }
        rt_cmd[k].src_ep      = src_ep;
        rt_cmd[k].dst_ep      = b->dstExtAddrInfo.dstEp;
        rt_cmd[k].cmd         = cmd;
        rt_cmd[k].no_dflt_rsp = no_dflt_rsp;
        rt_cmd[k].attempts    = 0;
        rt_cmd[k].gen++;
    }
}

static int rt_resend_cb(void *arg) {
    (void)arg;
    rt_resend_posted = 0;
    for (int k = 0; k < RT_CMD_SLOTS; k++) {
        if (!rt_cmd[k].used || !rt_cmd[k].armed) {
            continue;
        }
        rt_cmd[k].armed = 0;
        if (rt_cmd[k].gen != rt_cmd[k].armed_gen || rt_cmd[k].pending != 0) {
            continue;   // a newer command went out meanwhile: it supersedes this one
        }
        u16 dst = rt_cmd[k].dst;
        if (rt_cmd[k].attempts >= 2) {
            // The resend failed at the first hop too: search for a fresh route
            u8 searched = 0;
            for (u16 i = 0; i < ROUTING_TABLE_SIZE; i++) {
                nwk_routingTabEntry_t *r = &g_routingTab[i];
                if (r->dstAddr == dst && r->status == NWK_ROUTE_STATE_ACTIVE) {
                    r->status = NWK_ROUTE_STATE_DISCOVERY_INACTIVE;
                    searched  = 1;
                }
            }
            tl_zb_normal_neighbor_entry_t *nb = nwk_neTblGetByShortAddr(dst);
            if (nb != NULL && nb->outgoingCost != 0) {
                nb->outgoingCost = 0;   // no straight neighbour send either, until the target confirms us again
                searched         = 1;
            }
            if (searched) {
                (void)rt_search_allowed(dst);   // counts for the route guard's hold-off
            }
        } else {
            rt_fix_route(dst);   // a route through a relay that no longer confirms the link is repaired first
        }
        epInfo_t ep;
        TL_SETSTRUCTCONTENT(ep, 0);
        ep.dstAddrMode       = APS_SHORT_DSTADDR_WITHEP;
        ep.dstAddr.shortAddr = dst;
        ep.dstEp             = rt_cmd[k].dst_ep;
        ep.profileId         = HA_PROFILE_ID;
        status_t st = zcl_sendCmd(rt_cmd[k].src_ep, &ep, ZCL_CLUSTER_CLOSURES_WINDOW_COVERING, rt_cmd[k].cmd,
                                  TRUE, ZCL_FRAME_CLIENT_SERVER_DIR, rt_cmd[k].no_dflt_rsp, 0, ZCL_SEQ_NUM, 0, NULL);
        if (st == ZCL_STA_SUCCESS) {
            rt_cmd[k].pending++;
        }
    }
    return -1;   // one-shot
}

// A cover command to dst finished with status
static void rt_cover_confirmed(u16 dst, u8 status) {
    int k = rt_cmd_find(dst, 0);
    if (k < 0) {
        return;
    }
    if (rt_cmd[k].pending > 0) {
        rt_cmd[k].pending--;
    }
    if (status != 0xE9 && status != 0xE1) {
        return;   // delivered to the first hop, or a failure that comes too late to resend safely
    }
    // If it went via the coordinator, the coordinator keeps its place only while its link status lists us
    // (rt_coord_ok): one failed send is usually interference, but the 2-minute memory no longer applies.
    for (u16 i = 0; i < ROUTING_TABLE_SIZE; i++) {
        nwk_routingTabEntry_t *r = &g_routingTab[i];
        if (r->dstAddr == dst && r->status == NWK_ROUTE_STATE_ACTIVE && r->nextHopAddr == 0x0000) {
            rt_coord_failed = 1;
            break;
        }
    }
    if (rt_cmd[k].pending != 0 || rt_cmd[k].attempts >= RT_RESEND_MAX) {
        return;
    }
    rt_cmd[k].attempts++;
    rt_cmd[k].armed     = 1;
    rt_cmd[k].armed_gen = rt_cmd[k].gen;
    if (!rt_resend_posted) {
        // from the main loop, not from inside the confirm
        if (ev_timer_taskPost(rt_resend_cb, NULL, 1) != NULL) {
            rt_resend_posted = 1;
        } else {
            rt_cmd[k].armed = 0;
        }
    }
}

// ---- confirm callback (every endpoint) -----------------------------------------------------------------
void zigbee_routing_data_confirm(void *arg) {
    apsdeDataConf_t *cnf = (apsdeDataConf_t *)arg;
    if (cnf == NULL) {
        return;
    }
    rt_update_uptime();
    // 0xD0 route discovery failed, 0xD1 route error: no route to the coordinator, which no longer confirms us
    if ((cnf->status == 0xD0 || cnf->status == 0xD1) && !rt_coord_alive() &&
        ((cnf->dstAddrMode == APS_SHORT_DSTADDR_WITHEP && cnf->dstAddr.addr_short == 0x0000) ||
         (cnf->dstAddrMode == APS_LONG_DSTADDR_WITHEP && rt_is_coordinator(cnf->dstAddr.addr_long)))) {
        rt_quiet_until  = rt_uptime_s + RT_COORD_QUIET_S;
        rt_coord_failed = 1;
    }
    if (cnf->clusterId != ZCL_CLUSTER_CLOSURES_WINDOW_COVERING) {
        return;
    }
    u16 dst = 0xFFFF;
    if (cnf->dstAddrMode == APS_SHORT_DSTADDR_WITHEP || cnf->dstAddrMode == APS_SHORT_GROUPADDR_NOEP) {
        dst = cnf->dstAddr.addr_short;
    } else if (cnf->dstAddrMode == APS_LONG_DSTADDR_WITHEP) {
        // Both out-parameters are written on success (a NULL idx would be a write to address 0)
        u16 short_addr = 0xFFFE;
        u16 map_idx    = 0;
        if (tl_zbShortAddrByExtAddr(&short_addr, cnf->dstAddr.addr_long, &map_idx) == TL_RETURN_INVALID) {
            short_addr = 0xFFFE;
        }
        dst = short_addr;
    }
    rt_cover_confirmed(dst, cnf->status);
    if (cnf->status != 0) {
        rt_fix_route(dst);
    }
}

// ---- once a second -------------------------------------------------------------------------------------
static int rt_tick(void *arg) {
    (void)arg;
    rt_update_uptime();
    if (zb_isDeviceJoinedNwk()) {
        rt_conf_update();
        rt_coord_track();
        rt_fix_bound_routes(0);   // keep the targets' routes good between presses
    }
    return 0;   // keep the 1 s period
}

void zigbee_routing_init(void) {
    static u8 started;
    if (started) {
        return;
    }
    started      = 1;
    rt_last_tick = clock_time();
    ev_timer_taskPost(rt_tick, NULL, 1000);
}
