/*
 * RAM-check layers for the ESP32-S3 box (RESULTS-ESP32S3-RAM-2026-12-09.md). Build-only: nothing here has run.
 *
 * Each block uses the subsystem the way the box would (mount the eMMC, bring Wi-Fi up as station + access point,
 * serve the phone over HTTP, POST to AeroSync over TLS, advertise over Bluetooth LE), so the linker keeps what the
 * box would keep. It runs at boot from SYS_INIT; on a board it would try to do all of it, which is not the point.
 */
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <string.h>

#if defined(CONFIG_FILE_SYSTEM)
#include <zephyr/fs/fs.h>
#include <ff.h>
static FATFS fat;
static struct fs_mount_t mmc_mnt = {
	.type = FS_FATFS,
	.fs_data = &fat,
	.mnt_point = "/MMC:",
};
static void layer_fs(void)
{
	struct fs_file_t f;

	if (fs_mount(&mmc_mnt) != 0) {
		return;
	}
	fs_file_t_init(&f);
	if (fs_open(&f, "/MMC:/session.jsonl", FS_O_CREATE | FS_O_WRITE | FS_O_APPEND) == 0) {
		fs_write(&f, "{}\n", 3);
		fs_sync(&f);
		fs_close(&f);
	}
}
#else
static void layer_fs(void) {}
#endif

#if defined(CONFIG_WIFI)
#include <zephyr/net/net_if.h>
#include <zephyr/net/wifi_mgmt.h>
#include <zephyr/net/socket.h>
#include <zephyr/net/http/client.h>
#include <zephyr/net/http/server.h>
#include <zephyr/net/http/service.h>

static int status_handler(struct http_client_ctx *client, enum http_transaction_status status,
			  const struct http_request_ctx *request_ctx, struct http_response_ctx *response_ctx,
			  void *user_data)
{
	static const char body[] = "{\"recording\":false}";

	response_ctx->body = (const uint8_t *)body;
	response_ctx->body_len = sizeof(body) - 1;
	response_ctx->final_chunk = true;
	return 0;
}
static struct http_resource_detail_dynamic status_detail = {
	.common = {
		.type = HTTP_RESOURCE_TYPE_DYNAMIC,
		.bitmask_of_supported_http_methods = BIT(HTTP_GET),
	},
	.cb = status_handler,
};
static uint16_t app_port = 8000;
HTTP_SERVICE_DEFINE(app_service, NULL, &app_port, 2, 4, NULL, NULL, NULL);
HTTP_RESOURCE_DEFINE(status_resource, app_service, "/api/app/status", &status_detail);

static uint8_t resp_buf[1024];
static int upload_cb(struct http_response *rsp, enum http_final_call final, void *user_data)
{
	return 0;
}

static void layer_wifi(void)
{
	struct net_if *sta = net_if_get_wifi_sta();
	struct net_if *sap = net_if_get_wifi_sap();
	struct wifi_connect_req_params ap = {
		.ssid = (const uint8_t *)"aerobox", .ssid_length = 7,
		.security = WIFI_SECURITY_TYPE_NONE, .channel = 6, .band = WIFI_FREQ_BAND_2_4_GHZ,
	};
	struct wifi_connect_req_params st = {
		.ssid = (const uint8_t *)"hangar", .ssid_length = 6,
		.security = WIFI_SECURITY_TYPE_NONE, .channel = WIFI_CHANNEL_ANY,
	};

	if (sap) {
		net_mgmt(NET_REQUEST_WIFI_AP_ENABLE, sap, &ap, sizeof(ap));
	}
	if (sta) {
		net_mgmt(NET_REQUEST_WIFI_CONNECT, sta, &st, sizeof(st));
	}
	http_server_start();

	/* the AeroSync upload: one POST of a gzipped session file */
	struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(443)};
#if defined(CONFIG_NET_SOCKETS_SOCKOPT_TLS)
	int s = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TLS_1_2);
	sec_tag_t tags[] = {1};

	zsock_setsockopt(s, SOL_TLS, TLS_SEC_TAG_LIST, tags, sizeof(tags));
#else
	int s = zsock_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
#endif
	if (s < 0 || zsock_connect(s, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		return;
	}
	static const char *hdrs[] = {"X-Device-Token: x\r\n", NULL};
	struct http_request req = {
		.method = HTTP_POST, .url = "/api/upload", .host = "aerosync", .protocol = "HTTP/1.1",
		.header_fields = hdrs, .content_type_value = "application/gzip", .payload = "", .payload_len = 0,
		.response = upload_cb, .recv_buf = resp_buf, .recv_buf_len = sizeof(resp_buf),
	};
	http_client_req(s, &req, 5000, NULL);
	zsock_close(s);
}
#else
static void layer_wifi(void) {}
#endif

#if defined(CONFIG_BT)
#include <zephyr/bluetooth/bluetooth.h>
static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, (BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR)),
};
static void layer_bt(void)
{
	if (bt_enable(NULL) == 0) {
		bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, ad, ARRAY_SIZE(ad), NULL, 0);
	}
}
#else
static void layer_bt(void) {}
#endif

static int layers_init(void)
{
	layer_fs();
	layer_wifi();
	layer_bt();
	return 0;
}
SYS_INIT(layers_init, APPLICATION, 99);
