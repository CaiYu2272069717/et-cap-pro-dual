#include <libusb.h>

#include <cstdint>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

constexpr uint8_t kVideoClass = 0x0e;
constexpr uint8_t kVideoStreamingSubclass = 0x02;
constexpr uint8_t kClassSpecificInterface = 0x24;
constexpr uint8_t kVsFormatUncompressed = 0x04;
constexpr uint8_t kVsFrameUncompressed = 0x05;
constexpr uint8_t kVsFormatMjpeg = 0x06;
constexpr uint8_t kVsFrameMjpeg = 0x07;

std::string hex16(uint16_t value) {
  std::ostringstream out;
  out << "0x" << std::hex << std::setw(4) << std::setfill('0') << value;
  return out.str();
}

uint16_t le16(const unsigned char *data) {
  return static_cast<uint16_t>(data[0]) | (static_cast<uint16_t>(data[1]) << 8);
}

uint32_t le32(const unsigned char *data) {
  return static_cast<uint32_t>(data[0]) | (static_cast<uint32_t>(data[1]) << 8) |
         (static_cast<uint32_t>(data[2]) << 16) | (static_cast<uint32_t>(data[3]) << 24);
}

int fps_from_interval(uint32_t interval) {
  if (interval == 0) {
    return 0;
  }
  return static_cast<int>((10000000u + interval / 2u) / interval);
}

std::string fourcc_from_guid(const unsigned char *guid) {
  char text[5] = {static_cast<char>(guid[0]), static_cast<char>(guid[1]), static_cast<char>(guid[2]),
                  static_cast<char>(guid[3]), 0};
  for (int i = 0; i < 4; ++i) {
    if (text[i] < 32 || text[i] > 126) {
      return "GUID";
    }
  }
  return text;
}

std::string string_descriptor(libusb_device_handle *handle, uint8_t index) {
  if (!handle || index == 0) {
    return "";
  }
  unsigned char buffer[256] = {};
  int ret = libusb_get_string_descriptor_ascii(handle, index, buffer, sizeof(buffer));
  if (ret < 0) {
    return "";
  }
  return std::string(reinterpret_cast<char *>(buffer), static_cast<size_t>(ret));
}

std::string intervals_text(const unsigned char *data, uint8_t count) {
  std::ostringstream out;
  if (count == 0) {
    uint32_t min_interval = le32(data);
    uint32_t max_interval = le32(data + 4);
    uint32_t step_interval = le32(data + 8);
    out << fps_from_interval(max_interval) << ".." << fps_from_interval(min_interval)
        << " fps"
        << " (interval " << min_interval << ".." << max_interval << ", step " << step_interval << ")";
    return out.str();
  }

  for (uint8_t i = 0; i < count; ++i) {
    if (i) {
      out << "/";
    }
    uint32_t interval = le32(data + 4 * i);
    out << fps_from_interval(interval);
  }
  out << " fps";
  return out.str();
}

struct FormatState {
  uint8_t index = 0;
  std::string name = "UNKNOWN";
};

void parse_extra(const unsigned char *extra, int extra_length, FormatState &format) {
  int offset = 0;
  while (offset + 2 <= extra_length) {
    uint8_t length = extra[offset];
    uint8_t descriptor_type = extra[offset + 1];
    if (length < 3 || offset + length > extra_length) {
      break;
    }

    const unsigned char *desc = extra + offset;
    if (descriptor_type == kClassSpecificInterface) {
      uint8_t subtype = desc[2];
      if (subtype == kVsFormatMjpeg && length >= 11) {
        format.index = desc[3];
        format.name = "MJPG";
        std::cout << "  format_index=" << static_cast<int>(format.index) << " format=" << format.name
                  << " frame_descriptors=" << static_cast<int>(desc[4]) << "\n";
      } else if (subtype == kVsFormatUncompressed && length >= 27) {
        format.index = desc[3];
        format.name = fourcc_from_guid(desc + 5);
        std::cout << "  format_index=" << static_cast<int>(format.index) << " format=" << format.name
                  << " bits_per_pixel=" << static_cast<int>(desc[21])
                  << " frame_descriptors=" << static_cast<int>(desc[4]) << "\n";
      } else if ((subtype == kVsFrameMjpeg || subtype == kVsFrameUncompressed) && length >= 26) {
        uint8_t frame_index = desc[3];
        uint16_t width = le16(desc + 5);
        uint16_t height = le16(desc + 7);
        uint32_t min_bitrate = le32(desc + 9);
        uint32_t max_bitrate = le32(desc + 13);
        uint32_t max_frame_size = le32(desc + 17);
        uint32_t default_interval = le32(desc + 21);
        uint8_t interval_count = desc[25];
        int required = interval_count == 0 ? 38 : 26 + 4 * interval_count;
        std::cout << "    frame_index=" << static_cast<int>(frame_index) << " " << width << "x" << height
                  << " default_fps=" << fps_from_interval(default_interval)
                  << " intervals=";
        if (length >= required) {
          std::cout << intervals_text(desc + 26, interval_count);
        } else {
          std::cout << "truncated";
        }
        std::cout << " max_frame_bytes=" << max_frame_size << " bitrate=" << min_bitrate << ".." << max_bitrate
                  << "\n";
      }
    }

    offset += length;
  }
}

void dump_device(libusb_device *device) {
  libusb_device_descriptor descriptor{};
  int ret = libusb_get_device_descriptor(device, &descriptor);
  if (ret != 0) {
    std::cerr << "[ERR] libusb_get_device_descriptor: " << libusb_error_name(ret) << "\n";
    return;
  }

  libusb_device_handle *handle = nullptr;
  ret = libusb_open(device, &handle);
  std::string manufacturer;
  std::string product;
  std::string serial;
  if (ret == 0) {
    manufacturer = string_descriptor(handle, descriptor.iManufacturer);
    product = string_descriptor(handle, descriptor.iProduct);
    serial = string_descriptor(handle, descriptor.iSerialNumber);
    libusb_close(handle);
  }

  std::cout << "\n== " << (product.empty() ? "(no product string)" : product) << " "
            << hex16(descriptor.idVendor) << ":" << hex16(descriptor.idProduct) << " ==\n";
  std::cout << "manufacturer=\"" << manufacturer << "\" serial=\"" << serial << "\""
            << " bus=" << static_cast<int>(libusb_get_bus_number(device))
            << " address=" << static_cast<int>(libusb_get_device_address(device))
            << " usb=" << std::hex << std::setw(4) << std::setfill('0') << descriptor.bcdUSB
            << std::dec << "\n";

  for (uint8_t config_index = 0; config_index < descriptor.bNumConfigurations; ++config_index) {
    libusb_config_descriptor *config = nullptr;
    ret = libusb_get_config_descriptor(device, config_index, &config);
    if (ret != 0) {
      std::cerr << "[ERR] libusb_get_config_descriptor(" << static_cast<int>(config_index) << "): "
                << libusb_error_name(ret) << "\n";
      continue;
    }

    for (uint8_t interface_index = 0; interface_index < config->bNumInterfaces; ++interface_index) {
      const libusb_interface &interface = config->interface[interface_index];
      for (int alt_index = 0; alt_index < interface.num_altsetting; ++alt_index) {
        const libusb_interface_descriptor &alt = interface.altsetting[alt_index];
        if (alt.bInterfaceClass != kVideoClass || alt.bInterfaceSubClass != kVideoStreamingSubclass) {
          continue;
        }

        std::cout << "video_streaming_interface=" << static_cast<int>(alt.bInterfaceNumber)
                  << " alt=" << static_cast<int>(alt.bAlternateSetting)
                  << " endpoints=" << static_cast<int>(alt.bNumEndpoints) << "\n";
        FormatState format;
        parse_extra(alt.extra, alt.extra_length, format);

        for (uint8_t endpoint_index = 0; endpoint_index < alt.bNumEndpoints; ++endpoint_index) {
          const libusb_endpoint_descriptor &endpoint = alt.endpoint[endpoint_index];
          parse_extra(endpoint.extra, endpoint.extra_length, format);
        }
      }
    }

    libusb_free_config_descriptor(config);
  }
}

} // namespace

int main(int argc, char **argv) {
  uint16_t filter_vid = 0;
  uint16_t filter_pid = 0;
  if (argc == 3) {
    filter_vid = static_cast<uint16_t>(std::stoul(argv[1], nullptr, 16));
    filter_pid = static_cast<uint16_t>(std::stoul(argv[2], nullptr, 16));
  } else if (argc != 1) {
    std::cerr << "Usage: " << argv[0] << " [vid_hex pid_hex]\n";
    return 2;
  }

  libusb_context *context = nullptr;
  int ret = libusb_init(&context);
  if (ret != 0) {
    std::cerr << "[ERR] libusb_init: " << libusb_error_name(ret) << "\n";
    return 1;
  }

  libusb_device **devices = nullptr;
  ssize_t count = libusb_get_device_list(context, &devices);
  if (count < 0) {
    std::cerr << "[ERR] libusb_get_device_list: " << libusb_error_name(static_cast<int>(count)) << "\n";
    libusb_exit(context);
    return 1;
  }

  for (ssize_t i = 0; i < count; ++i) {
    libusb_device_descriptor descriptor{};
    ret = libusb_get_device_descriptor(devices[i], &descriptor);
    if (ret != 0) {
      continue;
    }
    if (filter_vid && (descriptor.idVendor != filter_vid || descriptor.idProduct != filter_pid)) {
      continue;
    }
    dump_device(devices[i]);
  }

  libusb_free_device_list(devices, 1);
  libusb_exit(context);
  return 0;
}
