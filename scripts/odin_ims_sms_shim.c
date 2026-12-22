#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <syslog.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <linux/qrtr.h>

typedef void (*qmi_wms_fn)(void *self, void *input, unsigned int timeout,
                           void *cancellable, void *callback, void *user_data);
typedef int (*qmi_set_bool_fn)(void *input, int value, void **error);
typedef int (*qmi_get_bool_fn)(void *input, int *value, void **error);

/* Query QMI WMS 0x0048 (GET_TRANSPORT_LAYER_INFO) over QRTR:
 * returns 1 if IMS SMS transport layer is registered (TLV 0x10 == 1), else 0. */
static int lookup_wms_port(uint32_t *node_out, uint32_t *port_out)
{
    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = {.tv_sec = 0, .tv_usec = 300000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_qrtr me = {0};
    socklen_t sl = sizeof(me);
    if (getsockname(fd, (struct sockaddr *)&me, &sl) < 0) {
        close(fd);
        return -1;
    }

    struct qrtr_ctrl_pkt pkt = {0};
    pkt.cmd = QRTR_TYPE_NEW_LOOKUP;
    pkt.server.service = 5; /* QMI_WMS */
    struct sockaddr_qrtr ctrl = {
        .sq_family = AF_QIPCRTR,
        .sq_node = me.sq_node,
        .sq_port = QRTR_PORT_CTRL,
    };
    if (sendto(fd, &pkt, sizeof(pkt), 0, (struct sockaddr *)&ctrl, sizeof(ctrl)) < 0) {
        close(fd);
        return -1;
    }

    int found = -1;
    for (int i = 0; i < 16; ++i) {
        struct qrtr_ctrl_pkt rsp = {0};
        ssize_t n = recv(fd, &rsp, sizeof(rsp), 0);
        if (n < (ssize_t)sizeof(rsp)) break;
        if (rsp.cmd == QRTR_TYPE_NEW_SERVER && rsp.server.service == 5 && rsp.server.port != 0) {
            *node_out = rsp.server.node;
            *port_out = rsp.server.port;
            found = 0;
            break;
        }
        if (rsp.cmd == QRTR_TYPE_NEW_SERVER && rsp.server.service == 0 && rsp.server.port == 0)
            break;
    }
    close(fd);
    return found;
}

static int is_ims_sms_registered(void)
{
    uint32_t node = 0, port = 0;
    if (lookup_wms_port(&node, &port) < 0) return 0;

    int fd = socket(AF_QIPCRTR, SOCK_DGRAM, 0);
    if (fd < 0) return 0;
    struct timeval tv = {.tv_sec = 0, .tv_usec = 500000};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_qrtr dst = {
        .sq_family = AF_QIPCRTR,
        .sq_node = node,
        .sq_port = port,
    };
    /* Bind subscription 0 (QMI_WMS 0x004c, TLV 0x01 = 0) */
    uint8_t bind_req[11] = {0x00, 0x01, 0x00, 0x4c, 0x00, 0x04, 0x00, 0x01, 0x01, 0x00, 0x00};
    uint8_t buf[256];
    if (sendto(fd, bind_req, sizeof(bind_req), 0, (struct sockaddr *)&dst, sizeof(dst)) > 0)
        (void)recv(fd, buf, sizeof(buf), 0);

    /* Query QMI_WMS 0x0048 (GET_TRANSPORT_LAYER_INFO) */
    uint8_t req[7] = {0x00, 0x02, 0x00, 0x48, 0x00, 0x00, 0x00};
    if (sendto(fd, req, sizeof(req), 0, (struct sockaddr *)&dst, sizeof(dst)) < 0) {
        close(fd);
        return 0;
    }
    ssize_t n = recv(fd, buf, sizeof(buf), 0);
    close(fd);
    if (n < 14) return 0;

    /* Parse TLVs starting at offset 7 */
    size_t off = 7;
    while (off + 3 <= (size_t)n) {
        uint8_t type = buf[off];
        uint16_t len = (uint16_t)(buf[off + 1] | (buf[off + 2] << 8));
        off += 3;
        if (off + len > (size_t)n) break;
        if (type == 0x10 && len >= 1)
            return buf[off] == 1;
        off += len;
    }
    return 0;
}

void qmi_client_wms_raw_send(void *self, void *input, unsigned int timeout,
                             void *cancellable, void *callback, void *user_data)
{
    static qmi_wms_fn real_fn = NULL;
    static qmi_set_bool_fn set_ims = NULL;
    static qmi_get_bool_fn get_ims = NULL;

    if (!real_fn) {
        real_fn = (qmi_wms_fn)dlsym(RTLD_NEXT, "qmi_client_wms_raw_send");
        set_ims = (qmi_set_bool_fn)dlsym(RTLD_DEFAULT, "qmi_message_wms_raw_send_input_set_sms_on_ims");
        get_ims = (qmi_get_bool_fn)dlsym(RTLD_DEFAULT, "qmi_message_wms_raw_send_input_get_sms_on_ims");
    }

    int ims_reg = is_ims_sms_registered();
    if (input && set_ims && ims_reg) {
        int existing = 0;
        if (!get_ims || !get_ims(input, &existing, NULL)) {
            int ok = set_ims(input, 1, NULL);
            syslog(LOG_INFO, "odin-ims-sms: raw_send ims_reg=1 set sms_on_ims=1 (ok=%d)", ok);
        }
    } else {
        syslog(LOG_INFO, "odin-ims-sms: raw_send ims_reg=%d (using default domain)", ims_reg);
    }

    if (real_fn)
        real_fn(self, input, timeout, cancellable, callback, user_data);
}

void qmi_client_wms_send_ack(void *self, void *input, unsigned int timeout,
                             void *cancellable, void *callback, void *user_data)
{
    static qmi_wms_fn real_fn = NULL;
    static qmi_set_bool_fn set_ims = NULL;
    static qmi_get_bool_fn get_ims = NULL;

    if (!real_fn) {
        real_fn = (qmi_wms_fn)dlsym(RTLD_NEXT, "qmi_client_wms_send_ack");
        set_ims = (qmi_set_bool_fn)dlsym(RTLD_DEFAULT, "qmi_message_wms_send_ack_input_set_sms_on_ims");
        get_ims = (qmi_get_bool_fn)dlsym(RTLD_DEFAULT, "qmi_message_wms_send_ack_input_get_sms_on_ims");
    }

    int ims_reg = is_ims_sms_registered();
    if (input && set_ims && ims_reg) {
        int existing = 0;
        if (!get_ims || !get_ims(input, &existing, NULL)) {
            int ok = set_ims(input, 1, NULL);
            syslog(LOG_INFO, "odin-ims-sms: send_ack ims_reg=1 set sms_on_ims=1 (ok=%d)", ok);
        }
    }

    if (real_fn)
        real_fn(self, input, timeout, cancellable, callback, user_data);
}
