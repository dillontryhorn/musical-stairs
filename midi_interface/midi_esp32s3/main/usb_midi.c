// This C File's Header
#include "usb_midi.h"

// 3rd Party Headers
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"

// Project Headers
#include "usb_midi_packet.h"

// The bulk of the USB connection logic is done in this file
// Dillon Tryhorn 2026

static const char *TAG = "usb_midi";
static usb_host_client_handle_t client;
static usb_device_handle_t device;
static usb_transfer_t *transfer;
static int interface_number = -1;
static uint8_t endpoint, new_address;
static bool busy, closing, cancel_requested;
static TickType_t sent_at;

// Optional keyboard-to-host MIDI, such as Note On/Off from played keys
static usb_midi_receiver_t receiver;
static usb_transfer_t *in_transfer;
static uint8_t in_endpoint;
static uint16_t in_packet_size;
static bool in_busy, in_cancel_requested;

// Log USB operation errors and return whether the operation succeeded
static bool check(esp_err_t err, const char *operation)
{
    // Log the operation name and error details if the USB operation failed
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "%s: %s", operation, esp_err_to_name(err));
    }
    return err == ESP_OK;
}

// Process USB host library events continuously in a background task
static void host_task(void *arg)
{
    // Keep processing USB host events for as long as the task is running
    while (1)
    {
        uint32_t flags;
        ESP_ERROR_CHECK(usb_host_lib_handle_events(portMAX_DELAY, &flags));
    }
}

// Track new USB device addresses and detect keyboard disconnections
static void device_event(const usb_host_client_event_msg_t *event, void *arg)
{
    // Save a newly connected USB device address for the next poll
    if (event->event == USB_HOST_CLIENT_EVENT_NEW_DEV)
    {
        new_address = event->new_dev.address;
    }
    // Clean up if the disconnected device is the current keyboard
    else if (event->event == USB_HOST_CLIENT_EVENT_DEV_GONE && event->dev_gone.dev_hdl == device)
    {
        closing = true;
        ESP_LOGI(TAG, "Keyboard disconnected");
    }
}

// Clear the busy flag after a MIDI transfer and flag the keyboard for cleanup on failure
static void transfer_done(usb_transfer_t *done)
{
    busy = false;
    // Clean up if a transfer fails or has an unexpected byte count while not already closing
    if (!closing && (done->status != USB_TRANSFER_STATUS_COMPLETED || done->actual_num_bytes != 4))
    {
        ESP_LOGE(TAG, "MIDI transfer failed (status %d); reconnect keyboard", done->status);
        closing = true;
    }
}

// Pass each channel message from the keyboard to the receiver, then wait for the next packet
// Transfer callbacks run inside usb_host_client_handle_events, so this runs in usb_midi_poll
static void in_transfer_done(usb_transfer_t *done)
{
    in_busy = false;
    // Disconnects and close_keyboard cancellations end the read loop without an error
    if (closing || done->status == USB_TRANSFER_STATUS_NO_DEVICE ||
        done->status == USB_TRANSFER_STATUS_CANCELED)
    {
        return;
    }
    if (done->status != USB_TRANSFER_STATUS_COMPLETED)
    {
        // Key input is optional: keep stair playback running and wait for a reconnect
        ESP_LOGW(TAG, "MIDI IN transfer failed (status %d); keyboard keys ignored until reconnect",
                 done->status);
        return;
    }
    // A bulk transfer can carry several four-byte USB MIDI events
    for (int offset = 0; offset + 4 <= done->actual_num_bytes; offset += 4)
    {
        uint8_t status, data1, data2;
        if (usb_midi_decode_packet(done->data_buffer + offset, &status, &data1, &data2))
        {
            receiver(status, data1, data2);
        }
    }
    if (check(usb_host_transfer_submit(done), "Read MIDI IN"))
    {
        in_busy = true;
    }
}

// Find a USB MIDI 1.0 streaming interface, its bulk OUT endpoint, and its optional bulk IN endpoint
// Descriptor reference: USB-MIDI 1.0, section 6 (MIDIStreaming descriptors)
// https://www.usb.org/sites/default/files/midi10.pdf
static bool find_endpoint(const usb_config_desc_t *config)
{
    const uint8_t *bytes = (const uint8_t *)config;
    int candidate = -1;
    uint8_t out_address = 0, in_address = 0;
    uint16_t in_size = 0;
    // Walk through the configuration descriptors while a descriptor header still fits
    for (int offset = 0; offset + 2 <= config->wTotalLength;)
    {
        const uint8_t *desc = bytes + offset;
        // Stop scanning if a descriptor is too short or extends past the configuration
        if (desc[0] < 2 || offset + desc[0] > config->wTotalLength)
        {
            break;
        }
        // Check each interface descriptor for a compatible USB MIDI streaming interface
        if (desc[1] == USB_B_DESCRIPTOR_TYPE_INTERFACE)
        {
            // The previous MIDI interface had an OUT endpoint, so keep it and its endpoints
            if (out_address != 0)
            {
                break;
            }
            candidate = -1;
            in_address = 0;
            // Reject an interface descriptor that is too short to read safely
            if (desc[0] < USB_INTF_DESC_SIZE)
            {
                return false;
            }
            const usb_intf_desc_t *intf = (const usb_intf_desc_t *)desc;

            // Keep the interface number only for MIDI 1.0 streaming when alternate setting is zero
            candidate = (intf->bInterfaceClass == 1 && intf->bInterfaceSubClass == 3 &&
                         intf->bInterfaceProtocol == 0 && intf->bAlternateSetting == 0)
                        ? intf->bInterfaceNumber : -1;
        }
        // Inspect valid endpoint descriptors belonging to the candidate MIDI interface
        else if (candidate >= 0 && desc[1] == USB_B_DESCRIPTOR_TYPE_ENDPOINT && desc[0] >= USB_EP_DESC_SIZE)
        {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)desc;
            // Select nonzero bulk endpoints that can carry a four-byte MIDI packet
            if ((ep->bmAttributes & 3) == USB_TRANSFER_TYPE_BULK &&
                USB_EP_DESC_GET_EP_NUM(ep) != 0 && USB_EP_DESC_GET_MPS(ep) >= 4)
            {
                if (!USB_EP_DESC_GET_EP_DIR(ep) && out_address == 0)
                {
                    out_address = ep->bEndpointAddress;
                }
                else if (USB_EP_DESC_GET_EP_DIR(ep) && in_address == 0)
                {
                    in_address = ep->bEndpointAddress;
                    in_size = USB_EP_DESC_GET_MPS(ep);
                }
            }
        }
        offset += desc[0];
    }
    if (out_address == 0)
    {
        return false;
    }
    interface_number = candidate;
    endpoint = out_address;
    in_endpoint = in_address;
    in_packet_size = in_size;
    return true;
}

// Start reading the keyboard's MIDI IN endpoint; failures leave stair playback unaffected
static void start_keyboard_input(void)
{
    if (receiver == NULL)
    {
        return;
    }
    if (in_endpoint == 0)
    {
        ESP_LOGW(TAG, "No USB MIDI bulk IN endpoint; keyboard keys will not light stairs");
        return;
    }
    // The host library requires IN transfers to be a whole number of max-size packets
    if (!check(usb_host_transfer_alloc(in_packet_size, 0, &in_transfer), "Allocate MIDI IN transfer"))
    {
        return;
    }
    in_transfer->device_handle = device;
    in_transfer->bEndpointAddress = in_endpoint;
    in_transfer->callback = in_transfer_done;
    in_transfer->num_bytes = in_packet_size;
    if (!check(usb_host_transfer_submit(in_transfer), "Read MIDI IN"))
    {
        return;
    }
    in_busy = true;
    ESP_LOGI(TAG, "Reading keyboard keys: IN endpoint 0x%02x", in_endpoint);
}

// Open the keyboard, claim its MIDI interface, and prepare a USB transfer
static void open_keyboard(uint8_t address)
{
    // Stop setup if the USB device cannot be opened
    if (!check(usb_host_device_open(client, address, &device), "Open keyboard"))
    {
        return;
    }

    const usb_config_desc_t *config;
    // Clean up if descriptors cannot be read or no compatible MIDI endpoint is found
    if (!check(usb_host_get_active_config_descriptor(device, &config), "Read descriptors") || !find_endpoint(config))
    {
        ESP_LOGW(TAG, "No USB MIDI 1.0 bulk OUT interface");
        closing = true;
        return;
    }
    int selected_interface = interface_number;
    interface_number = -1; // Only release the interface after a successful claim.

    // Clean up if the MIDI interface cannot be claimed
    if (!check(usb_host_interface_claim(client, device, selected_interface, 0), "Claim MIDI"))
    {
        closing = true;
        return;
    }
    interface_number = selected_interface;

    // Clean up if memory cannot be allocated for the MIDI transfer
    if (!check(usb_host_transfer_alloc(4, 0, &transfer), "Allocate MIDI transfer"))
    {
        closing = true;
        return;
    }
    transfer->device_handle = device;
    transfer->bEndpointAddress = endpoint;
    transfer->callback = transfer_done;
    transfer->num_bytes = 4;
    ESP_LOGI(TAG, "Keyboard ready: interface %d, OUT endpoint 0x%02x", interface_number, endpoint);
    start_keyboard_input();
}

// Cancel pending MIDI transfers and release keyboard resources once transfers finish
static void close_keyboard(void)
{
    // Halt and flush an active transfer if cancellation has not already been requested
    if (busy && !cancel_requested)
    {
        check(usb_host_endpoint_halt(device, endpoint), "Halt MIDI");
        cancel_requested = check(usb_host_endpoint_flush(device, endpoint), "Cancel MIDI");
    }
    // The key read is always pending while the keyboard is open, so cancel it the same way
    if (in_busy && !in_cancel_requested)
    {
        check(usb_host_endpoint_halt(device, in_endpoint), "Halt MIDI IN");
        in_cancel_requested = check(usb_host_endpoint_flush(device, in_endpoint), "Cancel MIDI IN");
    }
    // Wait for both transfer callbacks to finish the asynchronous cancellation before freeing resources
    if (busy || in_busy)
    {
        return;
    }

    // Release the MIDI interface only if it was successfully claimed
    if (interface_number >= 0)
    {
        // Leave cleanup pending so a failed interface release can be retried
        if (!check(usb_host_interface_release(client, device, interface_number), "Release MIDI"))
        {
            return;
        }
        interface_number = -1;
    }
    usb_host_transfer_free(transfer);
    transfer = NULL;
    usb_host_transfer_free(in_transfer);
    in_transfer = NULL;

    // Leave cleanup pending so a failed device close can be retried
    if (!check(usb_host_device_close(client, device), "Close keyboard"))
    {
        return;
    }
    device = NULL;
    in_endpoint = 0;
    closing = cancel_requested = in_cancel_requested = false;
}

// Initialize the USB host, register device callbacks, and start the host event task
// API reference for the host/client event loop, interface claims, and transfers
// https://docs.espressif.com/projects/esp-usb/en/latest/esp32s3/usb_host.html
// Library source: https://github.com/espressif/esp-usb/tree/master/host/usb
void usb_midi_init(usb_midi_receiver_t on_receive)
{
    receiver = on_receive;
    const usb_host_config_t host_config = {.intr_flags = ESP_INTR_FLAG_LEVEL1};
    ESP_ERROR_CHECK(usb_host_install(&host_config));
    const usb_host_client_config_t client_config =
    {
        .max_num_event_msg = 5,
        .async.client_event_callback = device_event,
    };
    ESP_ERROR_CHECK(usb_host_client_register(&client_config, &client));
    // Report a memory error if the USB host event task cannot be created
    ESP_ERROR_CHECK(xTaskCreate(host_task, "usb_host", 4096, NULL, 2, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}

// Process USB device events, handle MIDI timeouts, and open or close the keyboard as needed
void usb_midi_poll(void)
{
    esp_err_t err = usb_host_client_handle_events(client, 0);

    // Check event handling errors while ignoring the normal timeout when no events are waiting
    if (err != ESP_ERR_TIMEOUT)
    {
        check(err, "USB events");
    }

    // Host transfers have no built-in timeout, so cancel a keyboard that stops responding
    if (busy && !closing && xTaskGetTickCount() - sent_at >= pdMS_TO_TICKS(1000))
    {
        ESP_LOGE(TAG, "MIDI transfer timed out; reconnect keyboard");
        closing = true;
    }

    // Continue keyboard cleanup before handling any new connection
    if (closing)
    {
        close_keyboard();
        return;
    }

    // Open a newly detected device when no keyboard is currently connected
    if (!device && new_address)
    {
        uint8_t address = new_address;
        new_address = 0;
        open_keyboard(address);
    }
}

// Check whether the keyboard is connected with a prepared transfer and is not closing
bool usb_midi_ready(void)
{
    return device && transfer && !closing;
}

// Validate and submit a MIDI channel message when the keyboard is ready and not busy
bool usb_midi_send(uint8_t status, uint8_t data1, uint8_t data2)
{
    // Reject unavailable or busy keyboards and invalid messages before writing the transfer buffer
    if (!usb_midi_ready() || busy ||
        !usb_midi_encode_packet(status, data1, data2, transfer->data_buffer))
    {
        return false;
    }

    // Clean up and report failure if the MIDI transfer cannot be submitted
    if (!check(usb_host_transfer_submit(transfer), "Send MIDI"))
    {
        closing = true;
        return false;
    }
    busy = true;
    sent_at = xTaskGetTickCount();
    return true;
}
