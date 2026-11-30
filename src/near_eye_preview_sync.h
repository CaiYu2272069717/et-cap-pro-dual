#pragma once

namespace etcap {

// Near-eye inference runs asynchronously.  A completed result must be drawn
// on its own oriented frame, even when acquisition has already advanced to a
// newer sequence number.
inline bool nearEyeResultRenderable(bool hasProcessedFrame, bool hasOrientedFrame) {
  return hasProcessedFrame && hasOrientedFrame;
}

} // namespace etcap
