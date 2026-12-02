/*
 * Copyright 2017 Dius Computing Pty Ltd. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * - Redistributions of source code must retain the above copyright
 *   notice, this list of conditions and the following disclaimer.
 * - Redistributions in binary form must reproduce the above copyright
 *   notice, this list of conditions and the following disclaimer in the
 *   documentation and/or other materials provided with the
 *   distribution.
 * - Neither the name of the copyright holders nor the names of
 *   its contributors may be used to endorse or promote products derived
 *   from this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS
 * FOR A PARTICULAR PURPOSE ARE DISCLAIMED.  IN NO EVENT SHALL
 * THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT,
 * INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES
 * (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
 * SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT,
 * STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE)
 * ARISING IN ANY WAY OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED
 * OF THE POSSIBILITY OF SUCH DAMAGE.
 *
 * @author Johny Mattsson <jmattsson@dius.com.au>
 */

// Inspiration drawn from the old Python script "cp210x-program" @
//   http://cp210x-program.sourceforge.net/
// Alas I could not get it to work with the CP2105 chip I needed to reprogram,
// hence this rewrite.

#include <libusb-1.0/libusb.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <arpa/inet.h>
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <time.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define CP210X_CFG 0xff
#define TIMEOUT_MS 500
#define CFG_WRITE_TIMEOUT_MS 5000
// Max descriptor lengths (bLength), including the 2 byte header
#define MAX_SERIAL 128
#define MAX_NAME   255
#define MAX_MANUF  128


#define MODEL(n) (1u << (n))
#define MODELS_ALL (0xffffffff)

#define ITEM_VID   0x3701
#define ITEM_PID   0x3702
#define ITEM_NAME  0x3703
#define ITEM_MANUF 0x3714
#define ITEM_SERI  0x3704
#define ITEM_MODEL 0x370b
#define ITEM_FLUSH 0x370d
#define ITEM_MODE  0x3711

#define CP2102N_READ_CONFIG  0x000e
#define CP2102N_WRITE_CONFIG 0x370f

#define PARTNUM_CP2102N_QFN28 0x20
#define PARTNUM_CP2102N_QFN24 0x21
#define PARTNUM_CP2102N_QFN20 0x22

/* Config structore for 2102n devices is from
   https://www.silabs.com/documents/public/application-notes/AN978-cp210x-usb-to-uart-api-specification.pdf
*/
struct cp2102n_deviceDesc {
    uint8_t    bLength;
    uint8_t    bDescriptorType;
    uint16_t    bcdUSB;
    uint8_t    bDeviceClass;
    uint8_t    bDeviceSubClass;
    uint8_t    bDeviceProtocol;
    uint8_t    bMaxPacketSize0;
    uint16_t    set_ids_VID;
    uint16_t    set_ids_PID;
    uint16_t    set_ids_releaseVersion;
    uint8_t    iManufacturer;
    uint8_t    iProduct;
    uint8_t    iSerialNumber;
    uint8_t    bNumConfigurations;
} __attribute__((packed));

struct cp2102n_configDesc {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint16_t wTotalLength;
    uint8_t bNumInterfaces;
    uint8_t bConfigurationValue;
    uint8_t iConfiguration;
    uint8_t bitflags;
    uint8_t set_ids_maxPower_real;
} __attribute__((packed));

struct cp2102n_interfaceDescriptor {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bInterfaceNumber;
    uint8_t bAlternateSetting;
    uint8_t bNumEndpoints;
    uint8_t bInterfaceClass;
    uint8_t bInterfaceSubClass;
    uint8_t bInterfaceProtocol;
    uint8_t iInterface;
} __attribute__((packed));

struct cp2102n_bulk {
    uint8_t bLength;
    uint8_t bDescriptorType;
    uint8_t bEndpointAddress;
    uint8_t bmAttributes;
    uint16_t wMaxPacketSize;
    uint8_t bInterval;
} __attribute__((packed));

struct cp2102n_langDesc {
    uint16_t langDesc0;
    uint16_t langDesc1;
    uint8_t bitpadding;
} __attribute__((packed));

struct cp2102n_mfrDesc {
  uint8_t mfrDescLen;
  uint8_t usbStringDesc; // always 0x03
  char set_ids_manufacturerString[128];
  uint8_t bitpadding;
} __attribute__((packed));

struct cp2102n_prodDesc {
  uint8_t prodDescLen;
  uint8_t usbStringDesc; // always 0x03
  char set_ids_productString[256];
} __attribute__((packed));

struct cp2102n_serDesc {
  uint8_t serDescLen;
  uint8_t usbStringDesc; // always 0x03
  char set_ids_serialString[128];
} __attribute__((packed));

struct cp2102n_portSettings {
  uint8_t bitfields[23];
} __attribute__((packed));

struct cp2102n_commProp {
    uint16_t PacketLength;
    uint16_t PacketVersion;
    uint32_t ServiceMask;
    uint32_t Reserved1;
    uint32_t MaxTxQueue;
    uint32_t MaxRxQueue;
    uint32_t MaxBaud;
    uint32_t ProvSubType;
    uint32_t ProvCapabilities;
    uint32_t SettableParams;
    uint32_t SettableBaud;
    uint16_t SettableData;
    uint16_t SettableStopParity;
    uint32_t CurrentTxQueue;
    uint32_t CurrentRxQueue;
    uint32_t ProvSpec1;
    uint32_t ProvSpec2;
    char ProvChar[6];
} __attribute__((packed));

struct cp2102n_config {
    uint16_t configSize;
    uint8_t configVersion;
    uint8_t enableBootloader;
    uint8_t enableConfigUpdate;
    struct cp2102n_deviceDesc deviceDesc;
    struct cp2102n_configDesc configDesc;
    struct cp2102n_interfaceDescriptor interfaceDesc;
    struct cp2102n_bulk bulkOut;
    struct cp2102n_bulk bulkIn;
    struct cp2102n_langDesc langDesc;
    struct cp2102n_mfrDesc mfrDesc;
    struct cp2102n_prodDesc prodDesc;
    uint8_t useInternalSerial;
    struct cp2102n_serDesc serDesc;
    struct cp2102n_portSettings portSettings;
    struct cp2102n_commProp commProp;
    uint16_t rs485Setup;
    uint16_t rs485Hold;
    uint8_t flowOn;
    uint8_t flowOff;
    uint8_t clockDivider;
    uint16_t fletcherChecksum;
} __attribute__((packed));

_Static_assert (sizeof (struct cp2102n_config) == 0x2a6,
  "CP2102N config block must be 0x2a6 bytes");

#define CP2102N_CHECKSUM_LEN 2

typedef struct
{
  uint16_t vid;
  uint16_t pid;
} vid_pid_t;

static const vid_pid_t known[] =
{
  { 0x10C4, 0xEA60 },
  { 0x10C4, 0xEA70 }
};

typedef int (*param_read_fn) (libusb_device_handle *cp210x, uint16_t item, uint8_t *buffer, unsigned buflen);

typedef struct
{
  uint16_t value;
  uint16_t value_offs;
  uint32_t len;
  enum { CFG_INT8, CFG_INT16, CFG_STR } type;
  uint32_t on_model;
  param_read_fn get;
  const char *fmtstr;
} config_param_t;


// Verbose diagnostics are kept on stderr so normal output stays scriptable.
static bool verbose = false;
static unsigned transfer_number = 0;

static void debug (const char *fmt, ...)
{
  if (!verbose)
    return;
  va_list args;
  va_start (args, fmt);
  fprintf (stderr, "debug: ");
  vfprintf (stderr, fmt, args);
  va_end (args);
}

static void debug_dump (const char *label, const uint8_t *data, size_t len)
{
  if (!verbose)
    return;
  debug ("%s: %zu bytes (hex offsets)\n", label, len);
  for (size_t i = 0; i < len; i += 16)
  {
    fprintf (stderr, "debug: %04zx:", i);
    for (size_t j = i; j < len && j < i + 16; ++j)
      fprintf (stderr, " %02x", data[j]);
    fputc ('\n', stderr);
  }
}

// Log the exact setup packet and only the bytes actually returned for IN.
// No retries or extra transfers: preserve the programming sequence.
static int control_transfer (libusb_device_handle *dev, uint8_t type,
  uint8_t request, uint16_t value, uint16_t index, unsigned char *data,
  uint16_t length, unsigned timeout)
{
  if (!verbose)
    return libusb_control_transfer (dev, type, request, value, index, data, length, timeout);
  unsigned number = ++transfer_number;
  bool input = type & LIBUSB_ENDPOINT_IN;
  debug ("USB #%u %s bmRequestType=0x%02x bRequest=0x%02x "
    "wValue=0x%04x wIndex=0x%04x wLength=%u timeout=%u ms\n",
    number, input ? "IN" : "OUT", type, request, value, index, length, timeout);
  if (!input)
    debug_dump ("USB OUT payload", data, length);
  struct timespec start, end;
  bool timed = timespec_get (&start, TIME_UTC) == TIME_UTC;
  int ret = libusb_control_transfer (dev, type, request, value, index, data, length, timeout);
  timed = (timespec_get (&end, TIME_UTC) == TIME_UTC) && timed;
  debug ("USB #%u result=%d (%s), requested=%u bytes\n", number, ret,
    ret < 0 ? libusb_strerror (ret) : "success", length);
  if (timed)
    debug ("USB #%u elapsed=%.3f ms (wall clock)\n", number,
      (double)(end.tv_sec - start.tv_sec) * 1000.0 +
      (double)(end.tv_nsec - start.tv_nsec) / 1000000.0);
  if (input && ret > 0)
    debug_dump ("USB IN payload", data, (unsigned)ret < length ? (unsigned)ret : length);
  return ret;
}

static int read_vendor (libusb_device_handle *cp210x, uint16_t item, uint8_t *buffer, unsigned buflen)
{
  return control_transfer (cp210x,
    LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE,
    CP210X_CFG, item, 0, buffer, buflen, TIMEOUT_MS);
}

static int read_xid (libusb_device_handle *cp210x, uint16_t item, uint8_t *buffer, unsigned buflen)
{
  struct libusb_device_descriptor desc;
  memset (&desc, 0, sizeof (desc));
  int ret = libusb_get_device_descriptor (libusb_get_device (cp210x), &desc);
  if (ret < 0)
    return ret;
  if (item == ITEM_VID)
  {
    buffer[0] = desc.idVendor >> 8;
    buffer[1] = desc.idVendor;
  }
  else if (item == ITEM_PID)
  {
    buffer[0] = desc.idProduct >> 8;
    buffer[1] = desc.idProduct;
  }
  else
    memset (buffer, 0, 2);
  return buflen;
}

static int read_str (libusb_device_handle *cp210x, uint16_t item, uint8_t *buffer, unsigned buflen)
{
  struct libusb_device_descriptor desc;
  memset (&desc, 0, sizeof (desc));
  int ret = libusb_get_device_descriptor (libusb_get_device (cp210x), &desc);
  if (ret < 0)
    return ret;
  uint16_t index = 0;
  switch (item)
  {
    case ITEM_NAME: index = desc.iProduct; break;
    case ITEM_SERI: index = desc.iSerialNumber; break;
    case ITEM_MANUF: index = desc.iManufacturer; break;
  }
  return libusb_get_string_descriptor_ascii (
    cp210x, index, buffer, buflen);
}


// USB descriptor fields are little endian, regardless of host byte order
static uint16_t get_le16 (const void *field)
{
  const uint8_t *p = field;
  return p[0] | (p[1] << 8);
}

static void put_le16 (void *field, uint16_t value)
{
  uint8_t *p = field;
  p[0] = value;
  p[1] = value >> 8;
}

static uint16_t fletcher16(const uint8_t *dataIn, uint16_t bytes)
{
  uint16_t sum1 = 0xff, sum2 = 0xff;
  uint16_t tlen;
  while (bytes) {
    tlen = bytes >= 20 ? 20 : bytes;
    bytes -= tlen;

    do {
      sum2 += sum1 += *dataIn++;
    } while (--tlen);
    sum1 = (sum1 & 0xff) + (sum1 >> 8);
    sum2 = (sum2 & 0xff) + (sum2 >> 8);
  }
  /* Second reduction step to reduce sums to 8 bits */
  sum1 = (sum1 & 0xff) + (sum1 >> 8);
  sum2 = (sum2 & 0xff) + (sum2 >> 8);
  return sum2 << 8 | sum1;
}

static uint16_t cp2102n_checksum (const struct cp2102n_config *cfg)
{
  return fletcher16 ((const uint8_t *)cfg, sizeof (*cfg) - CP2102N_CHECKSUM_LEN);
}

static void debug_config (const char *label, const struct cp2102n_config *cfg)
{
  if (!verbose)
    return;
  debug ("%s: configSize=0x%04x version=0x%02x bootloader=0x%02x "
    "enableConfigUpdate=0x%02x VID:PID=%04x:%04x internalSerial=0x%02x "
    "checksum stored=0x%04x computed=0x%04x\n", label,
    get_le16 (&cfg->configSize), cfg->configVersion, cfg->enableBootloader,
    cfg->enableConfigUpdate, get_le16 (&cfg->deviceDesc.set_ids_VID),
    get_le16 (&cfg->deviceDesc.set_ids_PID), cfg->useInternalSerial,
    ntohs (cfg->fletcherChecksum), cp2102n_checksum (cfg));
}

// Identify every differing byte, including reserved fields and checksum.
static const char *config_field (size_t offset)
{
#define FIELD(member) \
  if (offset - offsetof (struct cp2102n_config, member) < \
      sizeof (((struct cp2102n_config *)0)->member)) return #member
  FIELD (deviceDesc.set_ids_VID);
  FIELD (deviceDesc.set_ids_PID);
  FIELD (configSize);
  FIELD (configVersion);
  FIELD (enableBootloader);
  FIELD (enableConfigUpdate);
  FIELD (deviceDesc);
  FIELD (configDesc);
  FIELD (interfaceDesc);
  FIELD (bulkOut);
  FIELD (bulkIn);
  FIELD (langDesc);
  FIELD (mfrDesc);
  FIELD (prodDesc);
  FIELD (useInternalSerial);
  FIELD (serDesc);
  FIELD (portSettings);
  FIELD (commProp);
  FIELD (rs485Setup);
  FIELD (rs485Hold);
  FIELD (flowOn);
  FIELD (flowOff);
  FIELD (clockDivider);
  FIELD (fletcherChecksum);
#undef FIELD
  return "unknown";
}

static void debug_diff (const char *label, const struct cp2102n_config *expected,
  const struct cp2102n_config *actual, const struct cp2102n_config *original)
{
  if (!verbose)
    return;
  const uint8_t *a = (const uint8_t *)expected;
  const uint8_t *b = (const uint8_t *)actual;
  const uint8_t *old = (const uint8_t *)original;
  size_t count = 0;
  debug ("%s (hex offsets, expected -> actual, original)\n", label);
  for (size_t i = 0; i < sizeof (*expected); ++i)
    if (a[i] != b[i])
    {
      debug ("offset 0x%04zx (%s): %02x -> %02x, original=%02x%s\n",
        i, config_field (i), a[i], b[i], old[i],
        b[i] == old[i] ? " (matches original)" : "");
      ++count;
    }
  debug ("%s: %zu differing bytes of %zu\n", label, count, sizeof (*expected));
}

// Reads the whole config block, and rejects it unless it is complete and
// its checksum is valid, so a bad read can never be written back.
static int cp2102n_read_config (libusb_device_handle *cp210x, struct cp2102n_config *cfg)
{
  memset (cfg, 0, sizeof (*cfg));

  int ret = control_transfer (cp210x,
    LIBUSB_ENDPOINT_IN | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE,
    CP210X_CFG, CP2102N_READ_CONFIG, 0,
    (uint8_t *)cfg, sizeof (*cfg), TIMEOUT_MS);
  if (ret < 0)
    return ret;
  if ((unsigned)ret != sizeof (*cfg))
  {
    fprintf (stderr, "error: short config read, got %d of %zu bytes\n",
      ret, sizeof (*cfg));
    return LIBUSB_ERROR_IO;
  }
  debug_config ("Read config", cfg);
  // checksum is stored big endian
  if (ntohs (cfg->fletcherChecksum) != cp2102n_checksum (cfg))
  {
    fprintf (stderr, "error: config checksum mismatch\n");
    return LIBUSB_ERROR_IO;
  }
  return ret;
}

static int cp2102n_write_config (libusb_device_handle *cp210x, struct cp2102n_config *cfg)
{
  // checksum must be in big endian
  cfg->fletcherChecksum = htons (cp2102n_checksum (cfg));
  debug_config ("Writing config", cfg);

  int ret = control_transfer (cp210x,
    LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE,
    CP210X_CFG, CP2102N_WRITE_CONFIG, 0,
    (uint8_t *)cfg, sizeof (*cfg), CFG_WRITE_TIMEOUT_MS);
  if (ret >= 0 && (unsigned)ret != sizeof (*cfg))
  {
    fprintf (stderr, "error: short config write, sent %d of %zu bytes\n",
      ret, sizeof (*cfg));
    return LIBUSB_ERROR_IO;
  }
  return ret;
}

static bool is_cp2102n (uint8_t model)
{
  return model >= PARTNUM_CP2102N_QFN28 && model <= PARTNUM_CP2102N_QFN20;
}

static const char *model_name (uint8_t model)
{
  static char s[8];
  switch (model)
  {
    case PARTNUM_CP2102N_QFN28: return "2N QFN28";
    case PARTNUM_CP2102N_QFN24: return "2N QFN24";
    case PARTNUM_CP2102N_QFN20: return "2N QFN20";
  }
  if (model < 10)
    snprintf (s, sizeof (s), "%u", model);
  else
    snprintf (s, sizeof (s), "? (%02x)", model);
  return s;
}

static bool model_matches (uint32_t on_model, uint8_t model)
{
  if (on_model == MODELS_ALL)
    return true;
  // Part numbers go above 31 (CP2102N), which MODEL() can't shift to
  return model < 32 && (on_model & MODEL (model));
}

static const config_param_t cfg_items[] =
{
  // Note: model entry must be first
  { ITEM_MODEL, 0, 1, CFG_INT8, MODELS_ALL, read_vendor, "Model: CP210%s\n" },

  // Aaarrgh - attempts to READ these through the vendor interface
  // got interpreted as a WRITE! Stupid 0000:0000 VID:PID *mutter*grumble*
  { ITEM_VID,  0, 2, CFG_INT16, MODELS_ALL, read_xid, "Vendor ID: %04hx\n" },
  { ITEM_PID,  0, 2, CFG_INT16, MODELS_ALL, read_xid, "Product ID: %04hx\n" },
  { ITEM_NAME, 0, 255, CFG_STR, MODELS_ALL, read_str, "Name: %s\n" },
  { ITEM_MANUF, 0, 255, CFG_STR, MODELS_ALL, read_str, "Manufacturer: %s\n" },
  { ITEM_SERI, 0, MAX_SERIAL, CFG_STR, MODELS_ALL, read_str, "Serial: %s\n" },

  { ITEM_FLUSH, 0, 1, CFG_INT8,  MODEL(5), read_vendor, "Flush buffers: %x\n" },
  { ITEM_MODE,  0, 2, CFG_INT16, MODEL(5), read_vendor, "SCI/ECI mode: %04hx\n" },
};

// Prints a UTF-16LE string descriptor from the config block as ASCII
static void print_descriptor_string (const char *fmtstr, const uint8_t *desc, size_t desclen)
{
  char str[128] = { 0, };
  // Never programmed descriptors are left as erased flash (0xff)
  if (desc[0] < 2 || desc[0] > desclen || desc[1] != 0x03)
    strcpy (str, "(not set)");
  else
  {
    for (size_t i = 2, o = 0; i + 1 < desc[0] && o < sizeof (str) - 1; i += 2)
      str[o++] = desc[i+1] ? '?' : (char)desc[i];
  }
  printf (fmtstr, str);
}

static void print_cp2102n_cfg (const struct cp2102n_config *cfg)
{
  printf ("Vendor ID: %04hx\n", get_le16 (&cfg->deviceDesc.set_ids_VID));
  printf ("Product ID: %04hx\n", get_le16 (&cfg->deviceDesc.set_ids_PID));
  print_descriptor_string ("Name: %s\n",
    (const uint8_t *)&cfg->prodDesc, sizeof (cfg->prodDesc));
  print_descriptor_string ("Manufacturer: %s\n",
    (const uint8_t *)&cfg->mfrDesc, offsetof (struct cp2102n_mfrDesc, bitpadding));
  print_descriptor_string ("Serial (user): %s\n",
    (const uint8_t *)&cfg->serDesc, sizeof (cfg->serDesc));
  printf ("Use internal serial: %d\n", cfg->useInternalSerial ? 1 : 0);
}

static void print_cp210x_cfg (libusb_device_handle *cp210x)
{
  uint8_t model = 0;
  for (unsigned i = 0; i < (sizeof (cfg_items)/sizeof (cfg_items[0])); ++i)
  {
    const config_param_t *item = &cfg_items[i];
    uint8_t buffer[256] = { 0, };
    if (!(i == 0 || model_matches (item->on_model, model)))
      continue;
    int ret =
      item->get (cp210x, item->value, buffer, sizeof (buffer));
    if (ret < 0)
      fprintf (stderr, "error: failed to read cfg item %04x: %s\n",
        item->value, libusb_strerror (ret));
     else
     {
       unsigned uret = (unsigned)ret;
       buffer[uret < sizeof (buffer) ? uret : sizeof (buffer) -1] = 0;
       switch (item->type)
       {
         case CFG_INT8:
           if (i == 0)
           {
             model = (uint8_t)buffer[0];
             printf (item->fmtstr, model_name (model));
           }
           else
             printf (item->fmtstr, (unsigned)buffer[0] + item->value_offs);
           break;
         case CFG_INT16:
           printf (item->fmtstr, ((uint16_t)buffer[0] << 8) | buffer[1]);
           break;
         case CFG_STR:
           printf (item->fmtstr, buffer);
           break;
       }
     }
  }

  if (is_cp2102n (model))
  {
    struct cp2102n_config cfg;
    int ret = cp2102n_read_config (cp210x, &cfg);
    if (ret < 0)
    {
      fprintf (stderr, "error: failed to read config: %s\n",
        libusb_strerror (ret));
      return;
    }
    print_descriptor_string ("Serial (user): %s\n",
      (const uint8_t *)&cfg.serDesc, sizeof (cfg.serDesc));
    printf ("Use internal serial: %d\n", cfg.useInternalSerial ? 1 : 0);
  }
}

static bool cp210x_set_cfg (libusb_device_handle *cp210x, uint16_t itemno, uint16_t index, uint8_t *data, uint16_t len)
{
  int ret = control_transfer (cp210x,
    LIBUSB_ENDPOINT_OUT | LIBUSB_REQUEST_TYPE_VENDOR | LIBUSB_RECIPIENT_DEVICE,
    CP210X_CFG, itemno, index, data, len, TIMEOUT_MS);
    if (ret < 0)
      fprintf (stderr, "error: failed to set cfg item %04x: %s\n",
        itemno, libusb_strerror (ret));
  return ret >= 0;
}

static bool cp210x_set_vid (libusb_device_handle *cp210x, uint16_t vid)
{
  return cp210x_set_cfg (cp210x, ITEM_VID, vid, NULL, 0);
}

static bool cp210x_set_pid (libusb_device_handle *cp210x, uint16_t pid)
{
  return cp210x_set_cfg (cp210x, ITEM_PID, pid, NULL, 0);
}

static bool cp210x_set_flush (libusb_device_handle *cp210x, uint8_t bitmap)
{
  return cp210x_set_cfg (cp210x, ITEM_FLUSH, 0, &bitmap, 1);
}

static bool cp210x_set_mode (libusb_device_handle *cp210x, uint16_t mode)
{
  return cp210x_set_cfg (cp210x, ITEM_MODE, 0, (uint8_t *)&mode, 2);
}

// Encodes str as a USB string descriptor of at most maxlen bytes (bLength).
// Nothing is written to out unless the whole string fits.
static bool encode_descriptor_string (uint8_t out[256], unsigned maxlen, const char *what, const char *str)
{
  size_t len = strlen (str);
  if (len * 2 + 2 > maxlen)
  {
    fprintf (stderr, "error: %s string is too long (max %u characters)\n",
      what, (maxlen - 2) / 2);
    return false;
  }
  for (size_t i = 0; i < len; ++i)
  {
    if (str[i] & 0x80)
    {
      fprintf (stderr, "error: only ASCII descriptor strings supported\n");
      return false;
    }
  }
  out[0] = len * 2 + 2;
  out[1] = 0x03;
  // poor-man's utf-16-le encoding
  for (size_t i = 0, o = 2; i < len; ++i, o += 2)
  {
    out[o] = str[i];
    out[o+1] = 0;
  }
  return true;
}

static bool cp210x_set_name (libusb_device_handle *cp210x, const char *name)
{
  uint8_t buffer[256];
  if (!encode_descriptor_string (buffer, MAX_NAME, "name", name))
    return false;
  return cp210x_set_cfg (cp210x, ITEM_NAME, 0, buffer, buffer[0]);
}

static bool cp210x_set_serial (libusb_device_handle *cp210x, const char *serial)
{
  uint8_t buffer[256];
  if (!encode_descriptor_string (buffer, MAX_SERIAL, "serial", serial))
    return false;
  return cp210x_set_cfg (cp210x, ITEM_SERI, 0, buffer, buffer[0]);
}

// Replaces a string descriptor of desclen bytes in the config block
static bool cp2102n_set_string (uint8_t *desc, size_t desclen, unsigned maxlen, const char *what, const char *str)
{
  uint8_t buffer[256];
  if (!encode_descriptor_string (buffer, maxlen, what, str))
    return false;
  memset (desc, 0, desclen);
  memcpy (desc, buffer, buffer[0]);
  return true;
}

static bool cp2102n_set_name (struct cp2102n_config *cfg, const char *name)
{
  return cp2102n_set_string ((uint8_t *)&cfg->prodDesc,
    sizeof (cfg->prodDesc), MAX_NAME, "name", name);
}

static bool cp2102n_set_serial (struct cp2102n_config *cfg, const char *serial)
{
  return cp2102n_set_string ((uint8_t *)&cfg->serDesc,
    sizeof (cfg->serDesc), MAX_SERIAL, "serial", serial);
}

static bool cp2102n_set_manuf (struct cp2102n_config *cfg, const char *manuf)
{
  return cp2102n_set_string ((uint8_t *)&cfg->mfrDesc,
    offsetof (struct cp2102n_mfrDesc, bitpadding), MAX_MANUF,
    "manufacturer", manuf);
}

static bool cp210x_reset (libusb_device_handle *cp210x)
{
  debug ("Resetting USB device after programming\n");
  int ret = libusb_reset_device (cp210x);
  debug ("USB reset result=%d (%s)\n", ret,
    ret < 0 ? libusb_strerror (ret) : "success");
  return ret == 0;
}


static bool recognised_cp210x_dev (uint16_t vid, uint16_t pid)
{
  for (unsigned i = 0; i < (sizeof (known)/sizeof (known[0])); ++i)
  {
    if (known[i].vid == vid && known[i].pid == pid)
      return true;
  }
  return false;
}

static bool decimal_name (const char *name)
{
  if (!*name)
    return false;
  for (; *name; ++name)
    if (!isdigit ((unsigned char)*name))
      return false;
  return true;
}

static bool read_unsigned_file (const char *path, unsigned *value)
{
  FILE *file = fopen (path, "r");
  if (!file)
    return false;
  bool ok = fscanf (file, "%u", value) == 1;
  fclose (file);
  return ok;
}

// Find the tty created by the kernel driver for this USB device. The tty's
// sysfs parent is the USB interface, and its grandparent has busnum/devnum.
static bool find_usb_tty (libusb_device_handle *cp210x, char path[PATH_MAX],
  dev_t *rdev)
{
  libusb_device *device = libusb_get_device (cp210x);
  unsigned wanted_bus = libusb_get_bus_number (device);
  unsigned wanted_dev = libusb_get_device_address (device);
  DIR *ttys = opendir ("/sys/class/tty");
  if (!ttys)
  {
    debug ("Cannot inspect /sys/class/tty: %s\n", strerror (errno));
    return false;
  }

  bool found = false;
  struct dirent *entry;
  while ((entry = readdir (ttys)))
  {
    char sysfs[PATH_MAX];
    unsigned bus, dev;
    if (snprintf (sysfs, sizeof (sysfs),
          "/sys/class/tty/%s/device/../../busnum", entry->d_name) >=
        (int)sizeof (sysfs) || !read_unsigned_file (sysfs, &bus) ||
        snprintf (sysfs, sizeof (sysfs),
          "/sys/class/tty/%s/device/../../devnum", entry->d_name) >=
        (int)sizeof (sysfs) || !read_unsigned_file (sysfs, &dev) ||
        bus != wanted_bus || dev != wanted_dev ||
        snprintf (path, PATH_MAX, "/dev/%s", entry->d_name) >= PATH_MAX)
      continue;
    struct stat st;
    if (stat (path, &st) == 0 && S_ISCHR (st.st_mode))
    {
      *rdev = st.st_rdev;
      found = true;
      break;
    }
  }
  closedir (ttys);
  return found;
}

static bool process_using_device (dev_t rdev, pid_t *pid, char *comm,
  size_t commlen)
{
  DIR *processes = opendir ("/proc");
  if (!processes)
    return false;
  bool found = false;
  struct dirent *process;
  while (!found && (process = readdir (processes)))
  {
    if (!decimal_name (process->d_name) || atoi (process->d_name) == getpid ())
      continue;
    char path[PATH_MAX];
    if (snprintf (path, sizeof (path), "/proc/%s/fd", process->d_name) >=
        (int)sizeof (path))
      continue;
    DIR *fds = opendir (path);
    if (!fds)
      continue;
    struct dirent *fd;
    while ((fd = readdir (fds)))
    {
      if (!decimal_name (fd->d_name) ||
          snprintf (path, sizeof (path), "/proc/%s/fd/%s",
            process->d_name, fd->d_name) >= (int)sizeof (path))
        continue;
      struct stat st;
      if (stat (path, &st) == 0 && S_ISCHR (st.st_mode) && st.st_rdev == rdev)
      {
        *pid = atoi (process->d_name);
        snprintf (path, sizeof (path), "/proc/%s/comm", process->d_name);
        FILE *file = fopen (path, "r");
        if (!file || !fgets (comm, commlen, file))
          snprintf (comm, commlen, "unknown");
        if (file)
          fclose (file);
        comm[strcspn (comm, "\n")] = 0;
        found = true;
        break;
      }
    }
    closedir (fds);
  }
  closedir (processes);
  return found;
}

void syntax (void)
{
  fprintf (stderr,
"Syntax:\n"
"cp210x-cfg [-h ] |\n"
"           [-v] [-m vid:pid] [-d bus:dev]\n"
"           [ -l | [-V vid] [-P pid] [-F flush] [-M mode] [-N name] [-C manufacturer]\n"
"                  [-S serial] [-t 0/1]]\n"
"\n"
"  -h            This help\n"
"  -v            Verbose USB and config diagnostics on stderr\n"
"  -m vid:pid    Find and use first device with vid:pid\n"
"  -d bus:dev    Find and use device at bus:dev\n"
"  -l            List all CP210x devices connected\n"
"  -V vid        Program the given Vendor ID\n"
"  -P pid        Program the given Product ID\n"
"  -F flush      Program the given buffer flush bitmap (CP2105 only)\n"
"  -M mode       Program the given SCI/ECI mode (CP2105 only)\n"
"  -N name       Program the given product name string\n"
"  -C manufact.  Program the given manufacturer string (CP2102N only)\n"
"  -S serial     Program the given serial string\n"
"  -t 0/1        Use the programmed (0) or internal (1) serial (CP2102N only)\n"
"\n"
"Unless the -d option is used, the first found CP210x device is used.\n"
"If no programming options are used, the current values are printed.\n"
"\n"
  );
}


#define usb_err_out(msg,err,ec) \
  do { \
    fprintf (stderr, "error: " msg ": %s\n", libusb_strerror (err)); \
    exitcode = ec; \
    goto out; \
  } while (0)

int main (int argc, char *argv[])
{
  bool want_list = false;
  bool want_bus_dev = false;
  int want_bus = -1;
  int want_dev = -1;
  bool want_vid_pid = false;
  vid_pid_t want_vp = { 0, 0 };

  bool set_vid = false;
  uint16_t new_vid = 0x10c4;
  bool set_pid = false;
  uint16_t new_pid = 0xea70;
  bool set_flush = false;
  uint8_t new_flush = 0x33;
  bool set_mode = false;
  uint16_t new_mode = 0x0000;
  bool set_name = false;
  const char *new_name = 0;
  bool set_serial = false;
  const char *new_serial = 0;

  bool set_serial_int = false;
  bool new_serial_int = true;

  bool set_manuf = false;
  const char* new_manuf = 0;

  int exitcode = 0;

  int opt;
  while ((opt = getopt (argc, argv, "rvhld:m:V:P:F:M:N:S:t:C:")) != -1)
  {
    switch (opt)
    {
      case 'v': verbose = true; break;
      case 'h': syntax (); return 0;
      case 'l': want_list = true; break;
      case 'd':
      {
        want_bus_dev = true;
        char *p = NULL;
        want_bus = strtol (optarg, &p, 10);
        if (*p != '.')
        {
          fprintf (stderr, "error: bad format to -d option, expected n.n\n");
          return 10;
        }
        want_dev = strtol (++p, NULL, 0);
        break;
      }
      case 'm':
      {
        want_vid_pid = true;
        char *p = NULL;
        want_vp.vid = (uint16_t)strtol (optarg, &p, 16);
        if (*p != ':')
        {
          fprintf (stderr, "error: bad format to -m option, expected xxxx:xxxx\n");
          return 11;
        }
        want_vp.pid = (uint16_t)strtol (++p, NULL, 16);
        break;
      }
      case 'V': set_vid    = true; new_vid    = strtol (optarg, 0, 16); break;
      case 'P': set_pid    = true; new_pid    = strtol (optarg, 0, 16); break;
      case 'F': set_flush  = true; new_flush  = strtol (optarg, 0, 16); break;
      case 'M': set_mode   = true; new_mode   = strtol (optarg, 0, 16); break;
      case 'N': set_name   = true; new_name   = optarg; break;
      case 'S': set_serial = true; new_serial = optarg; break;
      case 'C': set_manuf  = true; new_manuf  = optarg; break;
      case 't': set_serial_int = true; new_serial_int = strtol(optarg, 0, 10); break;
      default:
        fprintf (stderr, "error: unknown option '%c'\n", opt);
        return 12;
    }
  }

  libusb_context *usb = 0;
  libusb_device_handle *cp210x = 0;
  struct libusb_device_descriptor desc;

  if (verbose)
    setvbuf (stdout, NULL, _IONBF, 0);
  if (verbose)
  {
    const struct libusb_version *version = libusb_get_version ();
    debug ("libusb %u.%u.%u.%u\n", version->major, version->minor,
      version->micro, version->nano);
  }
  int ret = libusb_init (&usb);
  if (ret != 0)
    usb_err_out ("Failed to open libusb", ret, 1);

  libusb_device **devices;
  ssize_t n = libusb_get_device_list (usb, &devices);
  if (n < 0)
    usb_err_out ("Failed to list USB devices", ret, 2);
  for (ssize_t i = 0; i < n; ++i)
  {
    memset (&desc, 0, sizeof (desc));
    libusb_get_device_descriptor (devices[i], &desc);
    uint16_t vid = desc.idVendor;
    uint16_t pid = desc.idProduct;
    int bus = libusb_get_bus_number (devices[i]);
    int dev = libusb_get_device_address (devices[i]);

    if ((want_vid_pid && vid == want_vp.vid && pid == want_vp.pid) ||
        (want_bus_dev && bus == want_bus && want_dev == dev) ||
        (!want_vid_pid && !want_bus_dev &&
         recognised_cp210x_dev (desc.idVendor, desc.idProduct)))
    {
      debug ("Selected %04x:%04x bus=%03d dev=%03d bcdDevice=%04x "
        "descriptor indexes manufacturer=%u product=%u serial=%u\n",
        vid, pid, bus, dev, desc.bcdDevice, desc.iManufacturer,
        desc.iProduct, desc.iSerialNumber);
      ret = libusb_open (devices[i], &cp210x);
      debug ("USB open result=%d\n", ret);
      if (ret != 0)
        usb_err_out ("Failed to open device", ret, 4);

      char buffer[256] = { 0, };
      ret = libusb_get_string_descriptor_ascii (
        cp210x, desc.iProduct, (unsigned char *)buffer, sizeof (buffer));
      if (ret < 0)
        usb_err_out ("Failed to read descriptor", ret, 5);

      printf ("ID %04x:%04x @ bus %03d, dev %03d: %s\n",
        vid, pid, bus, dev, buffer);
      if (want_list)
      {
        libusb_close (cp210x);
        cp210x = 0;
        continue;
      }
      else
        break;
    }
  }
  libusb_free_device_list (devices, 1);

  if (want_list)
    goto out; // done now

  if (!cp210x)
  {
    fprintf (stderr, "error: No device found.\n");
    exitcode = 3;
    goto out;
  }

  ret = libusb_set_auto_detach_kernel_driver (cp210x, 1);
  debug ("Auto-detach kernel driver result=%d\n", ret);
  if (verbose)
    debug ("Kernel driver active on interface 0: %d\n",
      libusb_kernel_driver_active (cp210x, 0));

  uint8_t model;

  print_cp210x_cfg (cp210x);

  ret = read_vendor(cp210x, ITEM_MODEL, &model, 1);
  if (ret < 0)
    usb_err_out("failed to read model", ret, 6);

  debug ("Programming part number=0x%02x (CP210%s)\n", model, model_name (model));

  // Refuse unsupported options before anything is written, as the older
  // chips can only be programmed once
  bool cp2102n = is_cp2102n (model);
  if (cp2102n && (set_flush || set_mode))
  {
    fprintf (stderr, "error: -F and -M are not supported on CP2102N\n");
    exitcode = 13;
    goto out;
  }
  if (!cp2102n && (set_manuf || set_serial_int))
  {
    fprintf (stderr, "error: -C and -t are only supported on CP2102N\n");
    exitcode = 13;
    goto out;
  }

  bool wants_programming = set_vid || set_pid || set_flush || set_mode || set_name || set_serial || set_manuf || set_serial_int;
  char tty[PATH_MAX];
  dev_t tty_rdev;
  pid_t owner;
  char owner_comm[64];
  if (wants_programming && find_usb_tty (cp210x, tty, &tty_rdev) &&
      process_using_device (tty_rdev, &owner, owner_comm, sizeof (owner_comm)))
  {
    fprintf (stderr, "error: %s is in use by PID %ld (%s); "
      "stop wirepas-sink.service before programming\n",
      tty, (long)owner, owner_comm);
    exitcode = 15;
    goto out;
  }

  bool programmed = false;
  if (cp2102n) {
    struct cp2102n_config cfg;

    ret = cp2102n_read_config(cp210x, &cfg);
    if (ret < 0)
      usb_err_out("failed to read config", ret, 7);

    struct cp2102n_config original = cfg;
    debug_config ("Original config", &original);

    // All changes go into a single config block, so none of them are
    // written unless all of them are valid
    bool valid = true;
    if (set_vid)
      put_le16 (&cfg.deviceDesc.set_ids_VID, new_vid);
    if (set_pid)
      put_le16 (&cfg.deviceDesc.set_ids_PID, new_pid);
    if (set_name)
      valid &= cp2102n_set_name (&cfg, new_name);
    if (set_serial)
      valid &= cp2102n_set_serial (&cfg, new_serial);
    if (set_manuf)
      valid &= cp2102n_set_manuf (&cfg, new_manuf);
    if (set_serial_int)
      cfg.useInternalSerial = new_serial_int ? 255 : 0;

    if (!valid)
    {
      fprintf (stderr, "error: config not written\n");
      exitcode = 14;
      goto out;
    }

    if (set_serial && cfg.useInternalSerial)
      fprintf (stderr, "warning: the device reports its internal serial, "
        "add -t 0 to use the programmed one\n");

    if (set_vid || set_pid || set_name || set_serial || set_manuf || set_serial_int) {
      debug_diff ("Requested changes (before checksum update)", &original, &cfg, &original);
      ret = cp2102n_write_config(cp210x, &cfg);
      if (ret < 0)
        usb_err_out("failed to write config", ret, 8);

      struct cp2102n_config written;
      ret = cp2102n_read_config (cp210x, &written);
      if (ret < 0)
        usb_err_out ("failed to read back config", ret, 9);
      debug_config ("Read-back config", &written);
      debug_diff ("Write verification", &cfg, &written, &original);
      if (memcmp (&written, &cfg, sizeof (cfg)) != 0)
      {
        fprintf (stderr, "error: config read back differs from what was written\n");
        exitcode = 9;
        goto out;
      }

      printf ("New config written and verified:\n");
      print_cp2102n_cfg (&written);
      programmed = true;
    }
  }
  else {
    if (set_vid)
      exitcode += cp210x_set_vid (cp210x, new_vid) ? 0 : 16;
    if (set_pid)
      exitcode += cp210x_set_pid (cp210x, new_pid) ? 0 : 32;
    if (set_flush)
      exitcode += cp210x_set_flush (cp210x, new_flush) ? 0 : 64;
    if (set_mode)
      exitcode += cp210x_set_mode (cp210x, new_mode) ? 0 : 128;
    if (set_name)
      exitcode += cp210x_set_name (cp210x, new_name) ? 0 : 256;
    if (set_serial)
      exitcode += cp210x_set_serial (cp210x, new_serial) ? 0 : 512;
    programmed = set_vid || set_pid || set_flush || set_mode || set_name || set_serial;
  }

  if (programmed) {
    cp210x_reset (cp210x);
    printf("IMPORTANT: Device needs to be replugged for some changes to take effect!\n");
  }

out:
  if (cp210x)
    libusb_close (cp210x);
  if (usb)
    libusb_exit (usb);
  // Only the low 8 bits reach the shell, which would turn the name (256)
  // and serial (512) failure bits into a successful exit
  debug ("Exit status=%d\n", exitcode > 255 ? 255 : exitcode);
  return exitcode > 255 ? 255 : exitcode;
}
