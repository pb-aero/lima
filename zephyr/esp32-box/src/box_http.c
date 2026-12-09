/*
 * box_http.c — the box's control over Wi-Fi (CONFIG_BOX_HTTP): its own access point (CONFIG_BOX_AP_SSID, WPA2 with
 * CONFIG_BOX_AP_PSK, or open when that is empty), 192.168.4.1 with a DHCP server, and two of aeronode's app routes
 * (src/aeronode/web/app_api.py @450cc88) on port 80:
 *   POST /api/app/record  {"action": "start"|"stop", "label"?}  -> 202 {"action", "ack"}; 400 on a bad body;
 *                                                                 409 while a request is still pending
 *   GET  /api/app/status  the box's snapshot (state, session, rows, write errors, EKF3 attitude and flags)
 * The routes take the same request as the collector's; the status body is the box's own, smaller one.
 * Built for the S3; not yet run on hardware.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/net/dhcpv4_server.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/sys/printk.h>

#include "box.h"

static char status_buf[512];

static int status_cb(struct http_client_ctx *client, enum http_transaction_status status,
		     const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
		     void *user_data)
{
	if (status != HTTP_SERVER_REQUEST_DATA_FINAL) {
		return 0;
	}
	int n = box_status_json(status_buf, sizeof(status_buf));

	response_ctx->status = n < 0 ? 500 : 200;
	response_ctx->body = (const uint8_t *)status_buf;
	response_ctx->body_len = n < 0 ? 0 : (size_t)n;
	response_ctx->final_chunk = true;
	return 0;
}

static char body[256], reply[256];
static size_t body_n;

/* the value of "key" in a flat JSON object, as a string ("" if absent); enough for {"action": .., "label": ..} */
static void json_str(const char *j, const char *key, char *out, size_t cap)
{
	char k[32];
	const char *p;

	out[0] = '\0';
	snprintf(k, sizeof(k), "\"%s\"", key);
	if ((p = strstr(j, k)) == NULL || (p = strchr(p + strlen(k), ':')) == NULL ||
	    (p = strchr(p, '"')) == NULL) {
		return;
	}
	p++;
	size_t n = 0;

	while (*p && *p != '"' && n + 1 < cap) {
		out[n++] = *p++;
	}
	out[n] = '\0';
}

static int record_cb(struct http_client_ctx *client, enum http_transaction_status status,
		     const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
		     void *user_data)
{
	if (status == HTTP_SERVER_TRANSACTION_ABORTED || status == HTTP_SERVER_TRANSACTION_COMPLETE) {
		body_n = 0;
		return 0;
	}
	size_t n = MIN(request_ctx->data_len, sizeof(body) - 1 - body_n);

	memcpy(body + body_n, request_ctx->data, n);
	body_n += n;
	if (status == HTTP_SERVER_REQUEST_DATA_MORE) {
		return 0;
	}
	body[body_n] = '\0';
	body_n = 0;

	char action[16], label[64];

	json_str(body, "action", action, sizeof(action));
	json_str(body, "label", label, sizeof(label));
	enum box_req r = strcmp(action, "start") == 0 ? BOX_REQ_START
			 : strcmp(action, "stop") == 0 ? BOX_REQ_STOP : BOX_REQ_NONE;
	int rc = r == BOX_REQ_NONE ? -EINVAL : box_request(r, label);

	if (rc == -EINVAL) {
		response_ctx->status = 400;
		snprintf(reply, sizeof(reply), "{\"error\": \"action must be \\\"start\\\" or \\\"stop\\\"\"}");
	} else if (rc != 0) {
		response_ctx->status = 409;
		snprintf(reply, sizeof(reply), "{\"error\": \"a start or stop is still pending\"}");
	} else {
		response_ctx->status = 202;
		snprintf(reply, sizeof(reply),
			 "{\"action\": \"%s\", \"ack\": \"watch /api/app/status: state and session change when the box "
			 "has done it\"}", action);
	}
	response_ctx->body = (const uint8_t *)reply;
	response_ctx->body_len = strlen(reply);
	response_ctx->final_chunk = true;
	return 0;
}

static struct http_resource_detail_dynamic status_detail = {
	.common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC, .bitmask_of_supported_http_methods = BIT(HTTP_GET)},
	.cb = status_cb,
};
static struct http_resource_detail_dynamic record_detail = {
	.common = {.type = HTTP_RESOURCE_TYPE_DYNAMIC, .bitmask_of_supported_http_methods = BIT(HTTP_POST)},
	.cb = record_cb,
};
static uint16_t port = 80;
HTTP_SERVICE_DEFINE(box_service, NULL, &port, 2, 4, NULL, NULL, NULL);
HTTP_RESOURCE_DEFINE(box_status, box_service, "/api/app/status", &status_detail);
HTTP_RESOURCE_DEFINE(box_record, box_service, "/api/app/record", &record_detail);

int box_http_start(void)
{
	struct net_if *ap = net_if_get_wifi_sap();

	if (ap == NULL) {
		ap = net_if_get_first_wifi();   /* one Wi-Fi interface without AP+STA mode: the AP runs on it */
	}
	if (ap == NULL) {
		printk("http: no Wi-Fi interface\n");
		return -ENODEV;
	}
	struct net_in_addr addr, mask, pool;

	net_addr_pton(NET_AF_INET, "192.168.4.1", &addr);
	net_addr_pton(NET_AF_INET, "255.255.255.0", &mask);
	net_if_ipv4_set_gw(ap, &addr);
	net_if_ipv4_addr_add(ap, &addr, NET_ADDR_MANUAL, 0);
	net_if_ipv4_set_netmask_by_addr(ap, &addr, &mask);
	pool = addr;
	pool.s4_addr[3] = 10;

	static struct wifi_connect_req_params p;

	p.ssid = (const uint8_t *)CONFIG_BOX_AP_SSID;
	p.ssid_length = sizeof(CONFIG_BOX_AP_SSID) - 1;
	p.psk = (const uint8_t *)CONFIG_BOX_AP_PSK;
	p.psk_length = sizeof(CONFIG_BOX_AP_PSK) - 1;
	p.security = p.psk_length ? WIFI_SECURITY_TYPE_PSK : WIFI_SECURITY_TYPE_NONE;
	p.channel = WIFI_CHANNEL_ANY;
	p.band = WIFI_FREQ_BAND_2_4_GHZ;
	int rc = net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, ap, &p, sizeof(p));
	int rd = net_dhcpv4_server_start(ap, &pool);
	int rh = http_server_start();

	printk("http: AP \"%s\" (%s) %d, DHCP %d, server %d: http://192.168.4.1/api/app/status\n", CONFIG_BOX_AP_SSID,
	       p.psk_length ? "WPA2" : "OPEN", rc, rd, rh);
	return rc || rd || rh ? -EIO : 0;
}
