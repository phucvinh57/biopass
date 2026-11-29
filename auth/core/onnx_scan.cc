#include "onnx_scan.h"

#include <cstddef>
#include <cstdint>

namespace biopass {

namespace {

// Deeper than any real model nests subgraphs; bounds the recursion.
constexpr int kMaxDepth = 32;

enum class Msg { Model, Graph, Node, Attribute, Tensor, SparseTensor, Function, TrainingInfo };

struct Reader {
  const uint8_t* p;
  const uint8_t* end;

  bool varint(uint64_t& out) {
    out = 0;
    for (int shift = 0; shift < 64; shift += 7) {
      if (p == end) {
        return false;
      }
      const uint8_t b = *p++;
      out |= static_cast<uint64_t>(b & 0x7f) << shift;
      if ((b & 0x80) == 0) {
        return true;
      }
    }
    return false;
  }

  bool skip(size_t n) {
    if (static_cast<size_t>(end - p) < n) {
      return false;
    }
    p += n;
    return true;
  }
};

// Message type of length-delimited field `field` inside `msg`, if it is one
// that can hold a tensor. Field numbers are from onnx.proto.
bool childOf(Msg msg, uint64_t field, Msg& child) {
  switch (msg) {
    case Msg::Model:
      if (field == 7) {
        child = Msg::Graph;
      } else if (field == 20) {
        child = Msg::TrainingInfo;
      } else if (field == 25) {
        child = Msg::Function;
      } else {
        return false;
      }
      return true;
    case Msg::TrainingInfo:
      // initialization and algorithm graphs.
      if (field == 1 || field == 2) {
        child = Msg::Graph;
        return true;
      }
      return false;
    case Msg::Graph:
      if (field == 1) {
        child = Msg::Node;
      } else if (field == 5) {
        child = Msg::Tensor;
      } else if (field == 15) {
        child = Msg::SparseTensor;
      } else {
        return false;
      }
      return true;
    case Msg::Function:
      if (field == 7) {
        child = Msg::Node;
        return true;
      }
      return false;
    case Msg::Node:
      if (field == 5) {
        child = Msg::Attribute;
        return true;
      }
      return false;
    case Msg::Attribute:
      if (field == 5 || field == 10) {
        child = Msg::Tensor;
      } else if (field == 6 || field == 11) {
        child = Msg::Graph;
      } else if (field == 22 || field == 23) {
        child = Msg::SparseTensor;
      } else {
        return false;
      }
      return true;
    case Msg::SparseTensor:
      // values and indices.
      if (field == 1 || field == 2) {
        child = Msg::Tensor;
        return true;
      }
      return false;
    case Msg::Tensor:
      return false;
  }
  return false;
}

OnnxScan scan(Reader r, Msg msg, int depth, bool* saw_ir_version) {
  if (depth > kMaxDepth) {
    return OnnxScan::Malformed;
  }
  while (r.p != r.end) {
    uint64_t key = 0;
    if (!r.varint(key)) {
      return OnnxScan::Malformed;
    }
    const uint64_t field = key >> 3;
    const unsigned wire = static_cast<unsigned>(key & 7);
    if (field == 0) {
      return OnnxScan::Malformed;
    }
    switch (wire) {
      case 0: {
        uint64_t value = 0;
        if (!r.varint(value)) {
          return OnnxScan::Malformed;
        }
        if (msg == Msg::Tensor && field == 14 && value != 0) {
          return OnnxScan::ExternalData;
        }
        if (msg == Msg::Model && field == 1 && saw_ir_version != nullptr) {
          *saw_ir_version = true;
        }
        break;
      }
      case 1:
        if (!r.skip(8)) {
          return OnnxScan::Malformed;
        }
        break;
      case 5:
        if (!r.skip(4)) {
          return OnnxScan::Malformed;
        }
        break;
      case 2: {
        uint64_t len = 0;
        if (!r.varint(len) || len > static_cast<uint64_t>(r.end - r.p)) {
          return OnnxScan::Malformed;
        }
        const Reader body{r.p, r.p + len};
        r.p += len;
        if (msg == Msg::Tensor && (field == 13 || field == 14)) {
          // external_data entries, or a packed data_location: refuse both.
          return OnnxScan::ExternalData;
        }
        Msg child;
        if (childOf(msg, field, child)) {
          const OnnxScan inner = scan(body, child, depth + 1, nullptr);
          if (inner != OnnxScan::Clean) {
            return inner;
          }
        }
        break;
      }
      default:
        // Groups (3, 4) are not used by ONNX; 6 and 7 are not wire types.
        return OnnxScan::Malformed;
    }
  }
  return OnnxScan::Clean;
}

}  // namespace

OnnxScan scanOnnx(std::string_view bytes) {
  if (bytes.empty()) {
    return OnnxScan::Malformed;
  }
  const auto* begin = reinterpret_cast<const uint8_t*>(bytes.data());
  bool saw_ir_version = false;
  const OnnxScan result = scan(Reader{begin, begin + bytes.size()}, Msg::Model, 0, &saw_ir_version);
  if (result == OnnxScan::Clean && !saw_ir_version) {
    return OnnxScan::Malformed;
  }
  return result;
}

}  // namespace biopass
