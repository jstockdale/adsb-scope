#include "usb/usb_host.h"
#include "usb_stream.h"

#ifndef portMAX_DELAY
#define portMAX_DELAY (TickType_t)0xffffffffUL
#endif

#define CTRL_OUT (USB_BM_REQUEST_TYPE_TYPE_VENDOR | USB_BM_REQUEST_TYPE_DIR_OUT)
#define CTRL_IN (USB_BM_REQUEST_TYPE_TYPE_VENDOR | USB_BM_REQUEST_TYPE_DIR_IN)

#define USB_SETUP_PACKET_INIT_CONTROL(setup_pkt_ptr, bm_reqtype, b_request, w_value, w_index, w_length) ({ \
    (setup_pkt_ptr)->bmRequestType = bm_reqtype;                                                           \
    (setup_pkt_ptr)->bRequest = b_request;                                                                 \
    (setup_pkt_ptr)->wValue = w_value;                                                                     \
    (setup_pkt_ptr)->wIndex = w_index;                                                                     \
    (setup_pkt_ptr)->wLength = w_length;                                                                   \
})

// How many dongles can have their transfers at once. One until a second
// slot is added (docs/DESIGN-DUAL-DONGLE.md, step 3c).
#define ADSB_USB_SLOTS 1

typedef struct class_adsb_dev class_adsb_dev;

typedef struct
{
    usb_host_client_handle_t client_hdl;
    uint8_t dev_addr;
    usb_device_handle_t dev_hdl;
    uint32_t actions;
    class_adsb_dev *usb;    // this device's transfers: a slot from esp_libusb_slot()
} class_driver_t;

// A continuous capture on one device (usb_stream.h).
typedef struct
{
    volatile bool running;
    bool dead;                  // cannot continue: nothing queued any more
    int in_flight;              // queued, callback not yet run
    int consec_errors;
    adsb_stream_cb_t cb;
    void *ctx;
    usb_device_handle_t dev_hdl;
    uint8_t ep;
    adsb_stream_stats_t stats;
} esp_libusb_stream_t;

// One slot: a device's transfers, allocated once and kept across unplug
// and replug, and the state of its control transfers and its stream.
// Completion callbacks find their slot through transfer->context.
struct class_adsb_dev
{
    bool is_adsb;
    uint8_t *response_buf;
    bool is_done;
    bool is_success;
    bool stall_detected;    // EP0 STALL detected — needs pipe recovery
    int bytes_transferred;
    usb_transfer_t *transfer;      // first stream transfer (also serves the synchronous read)
    usb_transfer_t *stream_xfer[ADSB_USB_XFER_COUNT]; // bulk transfers - allocated once, never freed
    usb_transfer_t *ctrl_transfer; // control transfer - pre-allocated once in init_adsb_dev
    esp_libusb_stream_t stream;
};

static const char *TAG_ADSB = "ADSB";
void init_adsb_dev();
// Slot i, or NULL if it was never allocated (init_adsb_dev allocates slot 0).
class_adsb_dev *esp_libusb_slot(int i);
void bulk_transfer_read_cb(usb_transfer_t *transfer);
void transfer_read_cb(usb_transfer_t *transfer);
int esp_libusb_bulk_transfer(class_driver_t *driver_obj, unsigned char endpoint, unsigned char *data, int length, int *transferred, unsigned int timeout);
int esp_libusb_control_transfer(class_driver_t *driver_obj, uint8_t bm_req_type, uint8_t b_request, uint16_t wValue, uint16_t wIndex, unsigned char *data, uint16_t wLength, unsigned int timeout);
void esp_libusb_get_string_descriptor_ascii(const usb_str_desc_t *str_desc, char *str);
void alloc_adsb_transfer(void);
int  esp_libusb_stream_start(class_driver_t *driver_obj, unsigned char endpoint, adsb_stream_cb_t cb, void *ctx);
void esp_libusb_stream_poll(class_driver_t *driver_obj, uint32_t timeout_ticks);
void esp_libusb_stream_stop(class_driver_t *driver_obj);
