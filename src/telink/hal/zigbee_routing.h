#ifndef _ZIGBEE_ROUTING_H_
#define _ZIGBEE_ROUTING_H_

// Routing fixes for direct (bound) control on the Telink Zigbee stack: see zigbee_routing.c.
// Include after the Telink headers.

// Once, when the endpoints are registered: starts the once-a-second check
void zigbee_routing_init(void);
// Endpoint confirm callback (af_endpointRegister's cnfCb): the outcome of every data request
void zigbee_routing_data_confirm(void *arg);
// Just before a bound Window Covering command from src_ep: repairs routes the next hop doesn't confirm
void zigbee_routing_before_cover_cmd(u8 src_ep);
// After zcl_sendCmd for that command: remembers it, so that it can be resent if the first hop loses it
void zigbee_routing_cover_cmd_sent(u8 zcl_status, u8 src_ep, u8 cmd, u8 no_dflt_rsp);

#endif
