#include "setup_ble.h"

#if CONFIG_BT_ENABLED

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "power_manager.h"
#include "psa/crypto.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "setup_transfer.h"
#include "wifi_mode.h"

#define TAG "setup_ble"
// 94df30xx-3bdb-479b-a07c-64a420e18c1b
#define SETUP_UUID(id)                                                                           \
    BLE_UUID128_INIT(0x1b, 0x8c, 0xe1, 0x20, 0xa4, 0x64, 0x7c, 0xa0, 0x9b, 0x47, 0xdb, 0x3b, id, \
                     0x30, 0xdf, 0x94)
static const ble_uuid128_t service = SETUP_UUID(0);
static const ble_uuid128_t challenge_uuid = SETUP_UUID(1);
static const ble_uuid128_t data_uuid = SETUP_UUID(2);

// Allocate only on setup boots. One request owns the buffers until the
// HTTP worker finishes, even if the central disconnects during a WiFi test.
static struct {
    httpd_handle_t server;
    const setup_actions_t *actions;
    struct ble_npl_callout deadline;
    uint16_t conn;
    uint8_t attempts;
    setup_deadline_t auth;
    SemaphoreHandle_t lock;
    psa_key_id_t key;
    uint8_t challenge[SETUP_CHALLENGE];
    setup_transfer_t transfer;
    uint8_t text[SETUP_TEXT_MAX + 1];
    uint8_t reply[SETUP_REPLY_MAX];
    size_t length;
    bool disconnected;
} *setup;

static bool import_key(const char *ssid, const char *password)
{
    char material[96];
    int n = snprintf(material, sizeof(material), "ESP Frame setup v1\n%s\n%s", ssid, password);
    uint8_t digest[32];
    size_t size;
    if (strlen(password) != SETUP_AP_PASSWORD_LEN || n <= 0 || n >= sizeof(material) ||
        psa_crypto_init() != PSA_SUCCESS ||
        psa_hash_compute(PSA_ALG_SHA_256, (uint8_t *) material, n, digest, sizeof(digest), &size) !=
            PSA_SUCCESS) {
        return false;
    }
    psa_key_attributes_t attrs = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_usage_flags(&attrs, PSA_KEY_USAGE_DECRYPT | PSA_KEY_USAGE_ENCRYPT);
    psa_set_key_algorithm(&attrs, PSA_ALG_GCM);
    psa_set_key_type(&attrs, PSA_KEY_TYPE_AES);
    psa_set_key_bits(&attrs, 256);
    return psa_import_key(&attrs, digest, size, &setup->key) == PSA_SUCCESS;
}

static size_t open_request(const uint8_t *packet, size_t length, uint8_t *text)
{
    size_t size;
    psa_status_t status = psa_aead_decrypt(setup->key, PSA_ALG_GCM, packet, SETUP_NONCE,
                                           setup->challenge, SETUP_CHALLENGE, packet + SETUP_NONCE,
                                           length - SETUP_NONCE, text, SETUP_TEXT_MAX, &size);
    return status == PSA_SUCCESS ? size : 0;
}

static size_t seal_reply(const uint8_t *nonce, const char *answer)
{
    size_t size;
    psa_status_t status = psa_aead_encrypt(
        setup->key, PSA_ALG_GCM, nonce, SETUP_NONCE, setup->challenge, SETUP_CHALLENGE,
        (const uint8_t *) answer, strlen(answer), setup->reply, sizeof(setup->reply), &size);
    return status == PSA_SUCCESS ? size : 0;
}

static void run_request(void *arg)
{
    size_t length =
        setup_process(setup->actions, &setup->transfer, setup->text, open_request, seal_reply);
    xSemaphoreTake(setup->lock, portMAX_DELAY);
    setup->length = setup->disconnected ? 0 : length;
    if (setup->length) {
        setup->auth.authenticated = true;
    }
    setup->transfer.busy = false;
    xSemaphoreGive(setup->lock);
}

static int exchange(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctx, void *arg)
{
    setup_transfer_t *t = &setup->transfer;
    uint8_t packet[240];
    int result = BLE_ATT_ERR_UNLIKELY;
    xSemaphoreTake(setup->lock, portMAX_DELAY);
    if (ctx->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t n = OS_MBUF_PKTLEN(ctx->om);
        if (n <= 20 && os_mbuf_copydata(ctx->om, 0, n, packet) == 0 && setup_write(t, packet, n)) {
            if (t->busy && httpd_queue_work(setup->server, run_request, NULL) != ESP_OK) {
                t->busy = false;
            } else {
                result = 0;
            }
        }
    } else if (ble_uuid_cmp(ctx->chr->uuid, &challenge_uuid.u) == 0) {
        if (setup_begin(t)) {
            setup->length = 0;
            setup->disconnected = false;
            esp_fill_random(setup->challenge, SETUP_CHALLENGE);
            result = os_mbuf_append(ctx->om, setup->challenge, SETUP_CHALLENGE);
        }
    } else {
        // Stay below MTU - 1 so clients never need a Read Blob request.
        size_t limit = ble_att_mtu(conn) - 2;
        size_t n = setup_read(t, setup->reply, setup->length, packet,
                              limit < sizeof(packet) ? limit : sizeof(packet));
        result = os_mbuf_append(ctx->om, packet, n);
    }
    xSemaphoreGive(setup->lock);
    return result ? BLE_ATT_ERR_UNLIKELY : 0;
}

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY,
     .uuid = &service.u,
     .characteristics =
         (struct ble_gatt_chr_def[]){
             {.uuid = &challenge_uuid.u, .access_cb = exchange, .flags = BLE_GATT_CHR_F_READ},
             {.uuid = &data_uuid.u,
              .access_cb = exchange,
              .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_WRITE},
             {0}}},
    {0}};

static atomic_bool running;

static void advertise(void);

static void disconnect_idle(void)
{
    int rc = ble_gap_terminate(setup->conn, BLE_ERR_REM_USER_CONN_TERM);
    if (rc) {
        ESP_LOGW(TAG, "Could not disconnect idle setup client (%d)", rc);
    }
}

// Reset only NimBLE. Its disconnect and sync callbacks discard the old
// transaction and resume advertising without interrupting WiFi setup.
static void recover_host(void)
{
    ble_npl_callout_stop(&setup->deadline);
    ble_hs_sched_reset(BLE_HS_ECONTROLLER);
}

// The app scans the QR before connecting, then authenticates with "info".
// Run on the host queue so the connection cannot change during termination.
static void auth_timeout(struct ble_npl_event *event)
{
    if (!running) {
        return;
    }
    bool terminate;
    xSemaphoreTake(setup->lock, portMAX_DELAY);
    uint32_t delay = setup_deadline_check(&setup->auth, esp_timer_get_time() / 1000, &terminate);
    xSemaphoreGive(setup->lock);
    if (delay) {
        if (ble_npl_callout_reset(&setup->deadline, ble_npl_time_ms_to_ticks32(delay + 10))) {
            ESP_LOGW(TAG, "Could not arm setup timeout");
            recover_host();
            return;
        }
    }
    if (terminate) {
        setup_drop_idle(&setup->attempts, false, disconnect_idle, recover_host);
    }
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    if (event->type == BLE_GAP_EVENT_DISCONNECT) {
        ESP_LOGI(TAG, "Setup client left (%d)", event->disconnect.reason);
        ble_npl_callout_stop(&setup->deadline);
        xSemaphoreTake(setup->lock, portMAX_DELAY);
        setup->auth.next_ms = 0;
        setup->disconnected = true;
        setup->length = 0;
        setup->transfer.ready = false;
        setup->transfer.page = 0;
        xSemaphoreGive(setup->lock);
        setup->conn = BLE_HS_CONN_HANDLE_NONE;
        if (ble_hs_synced()) {
            advertise();
        }
    } else if (event->type == BLE_GAP_EVENT_TERM_FAILURE && running &&
               setup->conn == event->term_failure.conn_handle && setup->attempts) {
        setup_drop_idle(&setup->attempts, true, disconnect_idle, recover_host);
    } else if (event->type == BLE_GAP_EVENT_CONNECT) {
        if (event->connect.status != 0) {
            advertise();
            return 0;
        }
        ESP_LOGI(TAG, "Setup client connected");
        setup->conn = event->connect.conn_handle;
        setup->attempts = 0;
        xSemaphoreTake(setup->lock, portMAX_DELAY);
        setup->auth = (setup_deadline_t){.next_ms = esp_timer_get_time() / 1000 + SETUP_AUTH_MS};
        xSemaphoreGive(setup->lock);
        auth_timeout(NULL);
    }
    return 0;
}

static void advertise(void)
{
    if (!running) {
        return;
    }
    uint8_t addr;
    const char *name = ble_svc_gap_device_name();
    struct ble_hs_adv_fields fields = {.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
                                       .uuids128 = &service,
                                       .num_uuids128 = 1,
                                       .uuids128_is_complete = 1,
                                       .name = (const uint8_t *) name,
                                       .name_len = strlen(name),
                                       .name_is_complete = 1};
    struct ble_gap_adv_params params = {.conn_mode = BLE_GAP_CONN_MODE_UND,
                                        .disc_mode = BLE_GAP_DISC_MODE_GEN};
    if (ble_hs_util_ensure_addr(0) || ble_hs_id_infer_auto(0, &addr) ||
        ble_gap_adv_set_fields(&fields) ||
        ble_gap_adv_start(addr, NULL, BLE_HS_FOREVER, &params, gap_event, NULL)) {
        ESP_LOGW(TAG, "Could not advertise setup; use WiFi");
    }
}

static void host_task(void *arg)
{
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void setup_ble_stop(void)
{
    if (atomic_exchange(&running, false) && nimble_port_stop() == ESP_OK) {
        ble_npl_callout_deinit(&setup->deadline);
        nimble_port_deinit();
    }
}

void setup_ble_start(httpd_handle_t server, const char *ssid, const char *password,
                     const setup_actions_t *actions)
{
    setup = heap_caps_calloc(1, sizeof(*setup), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!setup || !(setup->lock = xSemaphoreCreateMutex()) || !import_key(ssid, password) ||
        nimble_port_init() != ESP_OK) {
        goto failed;
    }
    setup->server = server;
    setup->actions = actions;
    ble_hs_cfg.sync_cb = advertise;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    char name[9];
    snprintf(name, sizeof(name), "PF-%s", ssid + strlen(ssid) - 5);
    if (ble_svc_gap_device_name_set(name) || ble_gatts_count_cfg(services) ||
        ble_gatts_add_svcs(services) ||
        ble_npl_callout_init(&setup->deadline, nimble_port_get_dflt_eventq(), auth_timeout, NULL)) {
        nimble_port_deinit();
        goto failed;
    }
    running = true;
    // nimble_port_freertos_init aborts when the host stack cannot be allocated.
    if (esp_nimble_enable(host_task) != ESP_OK) {
        running = false;
        ble_npl_callout_deinit(&setup->deadline);
        nimble_port_deinit();
        goto failed;
    }
    power_manager_set_before_sleep(setup_ble_stop);
    return;

failed:
    if (setup) {
        psa_destroy_key(setup->key);
        if (setup->lock) {
            vSemaphoreDelete(setup->lock);
        }
        free(setup);
        setup = NULL;
    }
    ESP_LOGW(TAG, "BLE setup unavailable; use WiFi");
}

#endif  // CONFIG_BT_ENABLED
