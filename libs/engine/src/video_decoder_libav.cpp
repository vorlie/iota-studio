// Copyright (C) 2026 Vorlie
// This file is part of Iota Studio.
//
// Iota Studio is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// Iota Studio is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
//
// See the LICENSE file for the full license text.
// SPDX-License-Identifier: GPL-3.0-or-later

#include "iota/engine/video_decoder.hpp"

#include "iota/core/utf8_path.hpp"

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libavutil/dict.h>
#include <libavutil/error.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace iota::engine {

namespace {

constexpr size_t kMaxCachedFrames = 16;
constexpr int kAvioBufferSize = 64 * 1024;

std::string avErrString(int errCode) {
  char buf[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(errCode, buf, sizeof(buf));
  return buf;
}

VideoColorSpace mapColorSpace(AVColorSpace cs, int width, int height) noexcept {
  switch (cs) {
    case AVCOL_SPC_BT709:
      return VideoColorSpace::Bt709;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M:
    case AVCOL_SPC_SMPTE240M:
      return VideoColorSpace::Bt601;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL:
      return VideoColorSpace::Bt2020;
    default:
      return (width >= 1280 || height >= 720) ? VideoColorSpace::Bt709 : VideoColorSpace::Bt601;
  }
}

void copyPlaneRows(std::vector<uint8_t>& dst,
                   int& dstStride,
                   const uint8_t* src,
                   int srcStride,
                   int rowBytes,
                   int rows) {
  if (!src || rowBytes <= 0 || rows <= 0) {
    dst.clear();
    dstStride = 0;
    return;
  }
  dstStride = rowBytes;
  dst.resize(static_cast<size_t>(rowBytes) * static_cast<size_t>(rows));
  for (int y = 0; y < rows; ++y) {
    std::memcpy(dst.data() + static_cast<size_t>(y) * static_cast<size_t>(rowBytes),
                src + static_cast<size_t>(y) * static_cast<size_t>(srcStride),
                static_cast<size_t>(rowBytes));
  }
}

struct MemoryIoState {
  iota::model::SharedBytes bytes;
  int64_t pos = 0;
};

int memReadPacket(void* opaque, uint8_t* buf, int bufSize) {
  auto* st = static_cast<MemoryIoState*>(opaque);
  if (!st || bufSize <= 0) return AVERROR_EOF;
  const int64_t total = static_cast<int64_t>(st->bytes.size());
  if (st->pos >= total) return AVERROR_EOF;
  const int64_t avail = total - st->pos;
  const int toRead = static_cast<int>(std::min<int64_t>(avail, bufSize));
  std::memcpy(buf, st->bytes.data() + st->pos, static_cast<size_t>(toRead));
  st->pos += toRead;
  return toRead;
}

int64_t memSeek(void* opaque, int64_t offset, int whence) {
  auto* st = static_cast<MemoryIoState*>(opaque);
  if (!st) return AVERROR(EINVAL);
  const int64_t total = static_cast<int64_t>(st->bytes.size());
  if (whence == AVSEEK_SIZE) return total;
  int64_t nextPos = st->pos;
  const int baseWhence = whence & ~AVSEEK_FORCE;
  if (baseWhence == SEEK_SET) nextPos = offset;
  else if (baseWhence == SEEK_CUR) nextPos += offset;
  else if (baseWhence == SEEK_END) nextPos = total + offset;
  else return AVERROR(EINVAL);
  if (nextPos < 0) return AVERROR(EINVAL);
  st->pos = std::min(nextPos, total);
  return st->pos;
}

class LibavVideoDecoder final : public IVideoDecoder {
 public:
  LibavVideoDecoder() = default;
  ~LibavVideoDecoder() override { close(); }

  bool openFromFile(const std::filesystem::path& path, std::string* outError) override {
    close();
    const std::string utf8 = iota::core::pathToUtf8(path);
    AVFormatContext* fmt = nullptr;
    const int rc = avformat_open_input(&fmt, utf8.c_str(), nullptr, nullptr);
    if (rc < 0 || !fmt) {
      if (outError) *outError = "Failed to open video '" + utf8 + "': " + avErrString(rc);
      return false;
    }
    return finishOpen(fmt, nullptr, {}, outError);
  }

  bool openFromMemory(iota::model::SharedBytes bytes,
                      std::string_view /*hintName*/,
                      std::string* outError) override {
    close();
    if (bytes.empty()) {
      if (outError) *outError = "Video memory buffer is empty.";
      return false;
    }
    memState_.bytes = std::move(bytes);
    memState_.pos = 0;

    uint8_t* ioBuf = static_cast<uint8_t*>(av_malloc(kAvioBufferSize));
    if (!ioBuf) {
      if (outError) *outError = "Out of memory allocating AVIO buffer.";
      memState_.bytes = {};
      return false;
    }
    AVIOContext* avio = avio_alloc_context(
        ioBuf, kAvioBufferSize, 0, &memState_, &memReadPacket, nullptr, &memSeek);
    if (!avio) {
      av_free(ioBuf);
      memState_.bytes = {};
      if (outError) *outError = "Failed to allocate AVIOContext.";
      return false;
    }

    AVFormatContext* fmt = avformat_alloc_context();
    if (!fmt) {
      av_freep(&avio->buffer);
      avio_context_free(&avio);
      memState_.bytes = {};
      if (outError) *outError = "Failed to allocate AVFormatContext.";
      return false;
    }
    fmt->pb = avio;
    fmt->flags |= AVFMT_FLAG_CUSTOM_IO;

    const int rc = avformat_open_input(&fmt, "memory", nullptr, nullptr);
    if (rc < 0 || !fmt) {
      if (fmt) avformat_close_input(&fmt);
      av_freep(&avio->buffer);
      avio_context_free(&avio);
      memState_.bytes = {};
      if (outError) *outError = "Failed to open memory video stream: " + avErrString(rc);
      return false;
    }
    return finishOpen(fmt, avio, std::move(memState_.bytes), outError);
  }

  void close() override {
    stopWorker();

    std::lock_guard<std::mutex> decodeLock(decodeMutex_);
    {
      std::lock_guard<std::mutex> cacheLock(cacheMutex_);
      cache_.clear();
      latestFrame_.reset();
      lastError_.clear();
    }
    if (swsCtx_) {
      sws_freeContext(swsCtx_);
      swsCtx_ = nullptr;
    }
    swsSrcW_ = 0;
    swsSrcH_ = 0;
    swsSrcFmt_ = AV_PIX_FMT_NONE;
    swsDstFmt_ = AV_PIX_FMT_NONE;

    if (avFrame_) av_frame_free(&avFrame_);
    if (swsFrame_) av_frame_free(&swsFrame_);
    if (pkt_) av_packet_free(&pkt_);
    if (codecCtx_) avcodec_free_context(&codecCtx_);
    if (fmtCtx_) avformat_close_input(&fmtCtx_);
    if (avioCtx_) {
      av_freep(&avioCtx_->buffer);
      avio_context_free(&avioCtx_);
    }
    memState_.bytes = {};
    memState_.pos = 0;
    videoStreamIdx_ = -1;
    info_ = {};
    hasDecodedOnce_ = false;
    reachedEof_ = false;
    lastDecodedPtsSec_ = 0.0;
    nextFrameSerial_ = 1;
    open_ = false;
  }

  bool isOpen() const noexcept override { return open_; }
  const VideoStreamInfo& info() const noexcept override { return info_; }

  std::shared_ptr<const DecodedVideoFrame> decodeFrameExactSync(
      double timeSec,
      std::string* outError) override {
    if (!open_) {
      if (outError) *outError = "Video decoder is not open.";
      return nullptr;
    }
    std::lock_guard<std::mutex> decodeLock(decodeMutex_);
    return seekAndDecodeLocked(timeSec, outError);
  }

  std::shared_ptr<const DecodedVideoFrame> requestFrameAsync(
      double timeSec,
      std::string* outError) override {
    if (!open_) {
      if (outError) *outError = "Video decoder is not open.";
      return nullptr;
    }

    const double clampedTarget = std::max(0.0, timeSec);
    std::shared_ptr<const DecodedVideoFrame> cachedHit;
    std::shared_ptr<const DecodedVideoFrame> nearestFallback;
    bool needDecode = false;
    {
      std::lock_guard<std::mutex> lock(cacheMutex_);
      cachedHit = findCoveringCachedLocked(clampedTarget);
      if (cachedHit) {
        if (outError && !lastError_.empty()) *outError = lastError_;
        return cachedHit;
      }
      needDecode = true;
      nearestFallback = findNearestCachedLocked(clampedTarget);
      if (!nearestFallback) nearestFallback = latestFrame_;
      pendingTargetSec_ = clampedTarget;
      hasPendingTarget_ = true;
    }

    if (needDecode) {
      startWorkerIfNeeded();
      workerCv_.notify_one();

      // If no frame has been decoded yet at startup, wait briefly so first draw isn't blank.
      if (!nearestFallback) {
        std::unique_lock<std::mutex> lock(cacheMutex_);
        workerDoneCv_.wait_for(lock, std::chrono::milliseconds(20), [&]() {
          return latestFrame_ != nullptr || !lastError_.empty();
        });
        cachedHit = findCoveringCachedLocked(clampedTarget);
        if (cachedHit) return cachedHit;
        nearestFallback = latestFrame_;
        if (outError && !lastError_.empty()) *outError = lastError_;
      }
    }
    return nearestFallback;
  }

 private:
  bool finishOpen(AVFormatContext* fmt,
                  AVIOContext* avio,
                  iota::model::SharedBytes ownedBytes,
                  std::string* outError) {
    fmtCtx_ = fmt;
    avioCtx_ = avio;
    memState_.bytes = std::move(ownedBytes);

    if (avformat_find_stream_info(fmtCtx_, nullptr) < 0) {
      if (outError) *outError = "Failed to inspect video streams.";
      close();
      return false;
    }

    int vIdx = av_find_best_stream(fmtCtx_, AVMEDIA_TYPE_VIDEO, -1, -1, nullptr, 0);
    if (vIdx < 0) {
      if (outError) *outError = "Container has no video stream.";
      close();
      return false;
    }
    videoStreamIdx_ = vIdx;
    AVStream* vStream = fmtCtx_->streams[videoStreamIdx_];

    bool hasAudio = false;
    for (unsigned int i = 0; i < fmtCtx_->nb_streams; ++i) {
      if (fmtCtx_->streams[i] && fmtCtx_->streams[i]->codecpar &&
          fmtCtx_->streams[i]->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
        hasAudio = true;
        break;
      }
    }

    bool alphaMetadata = false;
    if (AVDictionaryEntry* tag = av_dict_get(vStream->metadata, "alpha_mode", nullptr, 0)) {
      if (tag->value && std::strcmp(tag->value, "1") == 0) {
        alphaMetadata = true;
      }
    }

    const AVCodec* codec = nullptr;
    if (alphaMetadata) {
      if (vStream->codecpar->codec_id == AV_CODEC_ID_VP9) {
        codec = avcodec_find_decoder_by_name("libvpx-vp9");
      } else if (vStream->codecpar->codec_id == AV_CODEC_ID_VP8) {
        codec = avcodec_find_decoder_by_name("libvpx");
      }
    }
    if (!codec) {
      codec = avcodec_find_decoder(vStream->codecpar->codec_id);
    }
    if (!codec) {
      if (outError) *outError = "No suitable decoder found for video codec.";
      close();
      return false;
    }

    codecCtx_ = avcodec_alloc_context3(codec);
    if (!codecCtx_) {
      if (outError) *outError = "Failed to allocate AVCodecContext.";
      close();
      return false;
    }
    if (avcodec_parameters_to_context(codecCtx_, vStream->codecpar) < 0) {
      if (outError) *outError = "Failed to copy codec parameters.";
      close();
      return false;
    }
    codecCtx_->thread_count = 0;
    codecCtx_->thread_type = FF_THREAD_FRAME | FF_THREAD_SLICE;
    if (avcodec_open2(codecCtx_, codec, nullptr) < 0) {
      if (outError) *outError = "Failed to open video codec.";
      close();
      return false;
    }

    avFrame_ = av_frame_alloc();
    swsFrame_ = av_frame_alloc();
    pkt_ = av_packet_alloc();
    if (!avFrame_ || !swsFrame_ || !pkt_) {
      if (outError) *outError = "Failed to allocate decode frames/packet.";
      close();
      return false;
    }

    info_.width = vStream->codecpar->width;
    info_.height = vStream->codecpar->height;
    info_.hasAudio = hasAudio;
    info_.codecName = codec->name ? codec->name : "";
    const AVPixFmtDescriptor* desc =
        av_pix_fmt_desc_get(static_cast<AVPixelFormat>(vStream->codecpar->format));
    info_.hasAlpha = alphaMetadata || (desc != nullptr && (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0);

    AVRational rate = (vStream->avg_frame_rate.num > 0 && vStream->avg_frame_rate.den > 0)
                          ? vStream->avg_frame_rate
                          : vStream->r_frame_rate;
    const double fps = (rate.num > 0 && rate.den > 0) ? av_q2d(rate) : 30.0;
    info_.fps = (std::isfinite(fps) && fps >= 1.0 && fps <= 240.0) ? fps : 30.0;

    double dur = 0.0;
    if (vStream->duration != AV_NOPTS_VALUE && vStream->duration > 0) {
      dur = static_cast<double>(vStream->duration) * av_q2d(vStream->time_base);
    } else if (fmtCtx_->duration != AV_NOPTS_VALUE && fmtCtx_->duration > 0) {
      dur = static_cast<double>(fmtCtx_->duration) / static_cast<double>(AV_TIME_BASE);
    }
    info_.durationSec = (std::isfinite(dur) && dur > 0.0) ? dur : 0.0;
    info_.colorSpace = mapColorSpace(vStream->codecpar->color_space, info_.width, info_.height);
    info_.fullRange = (vStream->codecpar->color_range == AVCOL_RANGE_JPEG);

    open_ = true;
    return true;
  }

  double frameIntervalSec() const noexcept {
    return (info_.fps > 1.0) ? (1.0 / info_.fps) : (1.0 / 30.0);
  }

  std::shared_ptr<const DecodedVideoFrame> findCoveringCachedLocked(double targetSec) const {
    if (cache_.empty()) return nullptr;
    const double tol = 0.002;
    const double maxCover = frameIntervalSec() * 1.35;
    std::shared_ptr<const DecodedVideoFrame> best;
    for (size_t i = 0; i < cache_.size(); ++i) {
      const auto& f = cache_[i];
      if (f->ptsSec <= targetSec + tol) {
        best = f;
      } else {
        break;
      }
    }
    if (!best) return nullptr;
    if (targetSec - best->ptsSec <= maxCover) {
      return best;
    }
    if (reachedEof_ && best == cache_.back() && targetSec >= best->ptsSec) {
      return best;
    }
    return nullptr;
  }

  std::shared_ptr<const DecodedVideoFrame> findNearestCachedLocked(double targetSec) const {
    if (cache_.empty()) return nullptr;
    std::shared_ptr<const DecodedVideoFrame> best = cache_.front();
    double bestDist = std::abs(best->ptsSec - targetSec);
    for (const auto& f : cache_) {
      const double d = std::abs(f->ptsSec - targetSec);
      if (d < bestDist) {
        bestDist = d;
        best = f;
      }
    }
    return best;
  }

  void insertCacheLocked(std::shared_ptr<const DecodedVideoFrame> frame) {
    latestFrame_ = frame;
    for (auto& existing : cache_) {
      if (std::abs(existing->ptsSec - frame->ptsSec) < 1e-4) {
        existing = frame;
        return;
      }
    }
    cache_.push_back(std::move(frame));
    std::sort(cache_.begin(), cache_.end(),
              [](const auto& a, const auto& b) { return a->ptsSec < b->ptsSec; });
    while (cache_.size() > kMaxCachedFrames) {
      cache_.erase(cache_.begin());
    }
  }

  std::shared_ptr<const DecodedVideoFrame> convertFrameLocked(AVFrame* srcFrame, double ptsSec) {
    auto out = std::make_shared<DecodedVideoFrame>();
    const int w = srcFrame->width;
    const int h = srcFrame->height;
    if (w <= 0 || h <= 0) return nullptr;

    out->width = w;
    out->height = h;
    out->ptsSec = ptsSec;
    out->frameSerial = nextFrameSerial_++;
    out->colorSpace = mapColorSpace(srcFrame->colorspace, w, h);
    out->fullRange =
        (srcFrame->color_range == AVCOL_RANGE_JPEG) ||
        (srcFrame->format == AV_PIX_FMT_YUVJ420P);

    const AVPixelFormat srcFmt = static_cast<AVPixelFormat>(srcFrame->format);
    if (srcFmt == AV_PIX_FMT_YUV420P || srcFmt == AV_PIX_FMT_YUVJ420P) {
      out->layout = VideoPixelLayout::Yuv420P;
      out->uvWidth = (w + 1) / 2;
      out->uvHeight = (h + 1) / 2;
      copyPlaneRows(out->planeY, out->strideY, srcFrame->data[0], srcFrame->linesize[0], w, h);
      copyPlaneRows(out->planeU, out->strideU, srcFrame->data[1], srcFrame->linesize[1], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeV, out->strideV, srcFrame->data[2], srcFrame->linesize[2], out->uvWidth, out->uvHeight);
      return out;
    }

    if (srcFmt == AV_PIX_FMT_YUVA420P) {
      out->layout = VideoPixelLayout::Yuva420P;
      out->uvWidth = (w + 1) / 2;
      out->uvHeight = (h + 1) / 2;
      copyPlaneRows(out->planeY, out->strideY, srcFrame->data[0], srcFrame->linesize[0], w, h);
      copyPlaneRows(out->planeU, out->strideU, srcFrame->data[1], srcFrame->linesize[1], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeV, out->strideV, srcFrame->data[2], srcFrame->linesize[2], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeA, out->strideA, srcFrame->data[3], srcFrame->linesize[3], w, h);
      return out;
    }

    const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(srcFmt);
    const bool frameHasAlpha = info_.hasAlpha || (desc != nullptr && (desc->flags & AV_PIX_FMT_FLAG_ALPHA) != 0);
    const bool evenDims = ((w % 2) == 0) && ((h % 2) == 0);
    const AVPixelFormat dstFmt =
        !evenDims ? AV_PIX_FMT_RGBA : (frameHasAlpha ? AV_PIX_FMT_YUVA420P : AV_PIX_FMT_YUV420P);

    if (!swsCtx_ || swsSrcW_ != w || swsSrcH_ != h || swsSrcFmt_ != srcFmt || swsDstFmt_ != dstFmt) {
      if (swsCtx_) sws_freeContext(swsCtx_);
      swsCtx_ = sws_getContext(w, h, srcFmt, w, h, dstFmt, SWS_BILINEAR, nullptr, nullptr, nullptr);
      swsSrcW_ = w;
      swsSrcH_ = h;
      swsSrcFmt_ = srcFmt;
      swsDstFmt_ = dstFmt;
    }
    if (!swsCtx_) return nullptr;

    av_frame_unref(swsFrame_);
    swsFrame_->format = dstFmt;
    swsFrame_->width = w;
    swsFrame_->height = h;
    if (av_frame_get_buffer(swsFrame_, 32) < 0) return nullptr;
    sws_scale(swsCtx_, srcFrame->data, srcFrame->linesize, 0, h, swsFrame_->data, swsFrame_->linesize);

    if (dstFmt == AV_PIX_FMT_RGBA) {
      out->layout = VideoPixelLayout::Rgba8;
      copyPlaneRows(out->planeY, out->strideY, swsFrame_->data[0], swsFrame_->linesize[0], w * 4, h);
    } else if (dstFmt == AV_PIX_FMT_YUVA420P) {
      out->layout = VideoPixelLayout::Yuva420P;
      out->uvWidth = w / 2;
      out->uvHeight = h / 2;
      copyPlaneRows(out->planeY, out->strideY, swsFrame_->data[0], swsFrame_->linesize[0], w, h);
      copyPlaneRows(out->planeU, out->strideU, swsFrame_->data[1], swsFrame_->linesize[1], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeV, out->strideV, swsFrame_->data[2], swsFrame_->linesize[2], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeA, out->strideA, swsFrame_->data[3], swsFrame_->linesize[3], w, h);
    } else {
      out->layout = VideoPixelLayout::Yuv420P;
      out->uvWidth = w / 2;
      out->uvHeight = h / 2;
      copyPlaneRows(out->planeY, out->strideY, swsFrame_->data[0], swsFrame_->linesize[0], w, h);
      copyPlaneRows(out->planeU, out->strideU, swsFrame_->data[1], swsFrame_->linesize[1], out->uvWidth, out->uvHeight);
      copyPlaneRows(out->planeV, out->strideV, swsFrame_->data[2], swsFrame_->linesize[2], out->uvWidth, out->uvHeight);
    }
    return out;
  }

  std::shared_ptr<const DecodedVideoFrame> seekAndDecodeLocked(double rawTargetSec, std::string* outError) {
    double targetSec = std::max(0.0, rawTargetSec);
    if (info_.durationSec > 0.0) {
      targetSec = std::min(targetSec, std::max(0.0, info_.durationSec - 1e-4));
    }

    {
      std::lock_guard<std::mutex> lock(cacheMutex_);
      if (auto hit = findCoveringCachedLocked(targetSec)) {
        return hit;
      }
    }

    const bool backwards = !hasDecodedOnce_ || (targetSec < lastDecodedPtsSec_ - 0.002);
    const bool farForward = (targetSec - lastDecodedPtsSec_) > 1.25;
    if (backwards || farForward) {
      AVStream* vStream = fmtCtx_->streams[videoStreamIdx_];
      const double tb = av_q2d(vStream->time_base);
      const int64_t seekTs = (tb > 0.0 && targetSec > 0.01)
                                 ? static_cast<int64_t>(std::llround(targetSec / tb))
                                 : int64_t{0};
      av_seek_frame(fmtCtx_, videoStreamIdx_, seekTs, AVSEEK_FLAG_BACKWARD);
      avcodec_flush_buffers(codecCtx_);
      reachedEof_ = false;
      hasDecodedOnce_ = false;
    }

    std::shared_ptr<const DecodedVideoFrame> bestFrame;
    {
      std::lock_guard<std::mutex> lock(cacheMutex_);
      bestFrame = findNearestCachedLocked(targetSec);
      if (bestFrame && bestFrame->ptsSec > targetSec + 0.002) {
        bestFrame.reset();
      }
    }

    const double interval = frameIntervalSec();
    bool flushedDecoder = false;
    for (;;) {
      while (!flushedDecoder) {
        const int pktRc = av_read_frame(fmtCtx_, pkt_);
        if (pktRc == AVERROR_EOF) {
          avcodec_send_packet(codecCtx_, nullptr);
          flushedDecoder = true;
          break;
        }
        if (pktRc < 0) {
          if (outError) *outError = "Video read error: " + avErrString(pktRc);
          break;
        }
        if (pkt_->stream_index != videoStreamIdx_) {
          av_packet_unref(pkt_);
          continue;
        }
        const int sendRc = avcodec_send_packet(codecCtx_, pkt_);
        av_packet_unref(pkt_);
        if (sendRc < 0 && sendRc != AVERROR(EAGAIN)) {
          continue;
        }
        break;
      }

      bool stopReading = false;
      for (;;) {
        const int rxRc = avcodec_receive_frame(codecCtx_, avFrame_);
        if (rxRc == AVERROR(EAGAIN)) {
          break;
        }
        if (rxRc == AVERROR_EOF) {
          reachedEof_ = true;
          stopReading = true;
          break;
        }
        if (rxRc < 0) {
          stopReading = true;
          break;
        }

        const int64_t rawPts =
            (avFrame_->best_effort_timestamp != AV_NOPTS_VALUE)
                ? avFrame_->best_effort_timestamp
                : ((avFrame_->pts != AV_NOPTS_VALUE) ? avFrame_->pts : int64_t{0});
        double ptsSec = static_cast<double>(rawPts) * av_q2d(fmtCtx_->streams[videoStreamIdx_]->time_base);
        if (!std::isfinite(ptsSec) || ptsSec < 0.0) {
          ptsSec = hasDecodedOnce_ ? (lastDecodedPtsSec_ + interval) : 0.0;
        }

        const auto converted = convertFrameLocked(avFrame_, ptsSec);
        av_frame_unref(avFrame_);
        if (!converted) continue;

        hasDecodedOnce_ = true;
        lastDecodedPtsSec_ = ptsSec;
        {
          std::lock_guard<std::mutex> lock(cacheMutex_);
          insertCacheLocked(converted);
        }

        if (ptsSec <= targetSec + 0.002) {
          bestFrame = converted;
          if (ptsSec >= targetSec - interval * 0.25) {
            // Keep one step close enough? Still read one more only if needed; for speed if close:
          }
        } else {
          if (!bestFrame) bestFrame = converted;
          stopReading = true;
          break;
        }
      }

      if (stopReading || reachedEof_ || flushedDecoder) {
        break;
      }
    }

    if (!bestFrame) {
      std::lock_guard<std::mutex> lock(cacheMutex_);
      bestFrame = findNearestCachedLocked(targetSec);
    }
    return bestFrame;
  }

  void startWorkerIfNeeded() {
    if (workerRunning_) return;
    workerStop_ = false;
    workerRunning_ = true;
    workerThread_ = std::thread([this]() { workerLoop(); });
  }

  void stopWorker() {
    {
      std::lock_guard<std::mutex> lock(cacheMutex_);
      workerStop_ = true;
      hasPendingTarget_ = false;
    }
    workerCv_.notify_all();
    if (workerThread_.joinable()) {
      workerThread_.join();
    }
    workerRunning_ = false;
  }

  void workerLoop() {
    for (;;) {
      double targetSec = 0.0;
      {
        std::unique_lock<std::mutex> lock(cacheMutex_);
        workerCv_.wait(lock, [&]() { return workerStop_ || hasPendingTarget_; });
        if (workerStop_) return;
        targetSec = pendingTargetSec_;
        hasPendingTarget_ = false;
      }

      std::string err;
      {
        std::lock_guard<std::mutex> decodeLock(decodeMutex_);
        auto frame = seekAndDecodeLocked(targetSec, &err);
        if (!frame && !err.empty()) {
          std::lock_guard<std::mutex> lock(cacheMutex_);
          lastError_ = err;
        }
      }
      workerDoneCv_.notify_all();
    }
  }

  AVFormatContext* fmtCtx_ = nullptr;
  AVIOContext* avioCtx_ = nullptr;
  AVCodecContext* codecCtx_ = nullptr;
  AVFrame* avFrame_ = nullptr;
  AVFrame* swsFrame_ = nullptr;
  AVPacket* pkt_ = nullptr;
  SwsContext* swsCtx_ = nullptr;
  int swsSrcW_ = 0;
  int swsSrcH_ = 0;
  AVPixelFormat swsSrcFmt_ = AV_PIX_FMT_NONE;
  AVPixelFormat swsDstFmt_ = AV_PIX_FMT_NONE;

  MemoryIoState memState_{};
  int videoStreamIdx_ = -1;
  VideoStreamInfo info_{};
  bool open_ = false;
  bool hasDecodedOnce_ = false;
  bool reachedEof_ = false;
  double lastDecodedPtsSec_ = 0.0;
  uint64_t nextFrameSerial_ = 1;

  std::mutex decodeMutex_;
  mutable std::mutex cacheMutex_;
  std::vector<std::shared_ptr<const DecodedVideoFrame>> cache_;
  std::shared_ptr<const DecodedVideoFrame> latestFrame_;
  std::string lastError_;

  std::condition_variable workerCv_;
  std::condition_variable workerDoneCv_;
  std::thread workerThread_;
  double pendingTargetSec_ = 0.0;
  bool hasPendingTarget_ = false;
  bool workerStop_ = false;
  bool workerRunning_ = false;
};

}  // namespace

std::unique_ptr<IVideoDecoder> createVideoDecoder() {
  return std::make_unique<LibavVideoDecoder>();
}

bool isLibavDecoderAvailable() noexcept {
  return true;
}

}  // namespace iota::engine
