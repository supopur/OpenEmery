// MP4 (H.264, AAC) through AVAssetWriter. Built with ARC; Core Foundation objects are released by hand.

#include "oe/drivers/video_writer.hpp"

#import <AVFoundation/AVFoundation.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <system_error>
#include <utility>

namespace oe::drivers::video {

// Defined in video_writer.cpp.
std::filesystem::path path_from_utf8(const std::string& utf8);
std::filesystem::path temporary_beside(const std::filesystem::path& target, const char* extension);
Result<void> move_over(const std::filesystem::path& from, const std::filesystem::path& to);
std::uint32_t bit_rate_for(const VideoConfig& config);
Result<void> check_picture(const VideoConfig& config, std::size_t bytes);
Result<void> check_sound(const VideoConfig& config, std::size_t values);

bool system_available();
Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig& config);

namespace {

using Clock = std::chrono::steady_clock;

struct QueuedSound {
    CMSampleBufferRef buffer;
    std::uint64_t first; // sample frame
    std::uint64_t frames;
};

std::string describe(NSError* error, const char* what) {
    std::string message = what;
    if (error != nil) {
        message += ": ";
        message += error.localizedDescription.UTF8String;
        if (error.localizedFailureReason != nil) {
            message += " ";
            message += error.localizedFailureReason.UTF8String;
        }
    }
    return message;
}

// Frames and sound wait here until their input is ready; AVAssetWriter makes one wait for the other.
class AssetWriter final : public VideoWriter {
  public:
    explicit AssetWriter(VideoConfig config) : config_(std::move(config)) {
        const std::size_t frame = std::size_t{config_.width} * config_.height * 4;
        hard_limit_ = std::clamp<std::size_t>((std::size_t{512} << 20) / frame, 16, 240);
    }

    ~AssetWriter() override {
        @autoreleasepool {
            for (CVPixelBufferRef buffer : pictures_) {
                CVPixelBufferRelease(buffer);
            }
            for (const QueuedSound& item : sounds_) {
                CFRelease(item.buffer);
            }
            if (writer_ != nil && writer_.status == AVAssetWriterStatusWriting) {
                [writer_ cancelWriting];
            }
            adaptor_ = nil;
            video_ = nil;
            audio_ = nil;
            writer_ = nil;
            if (format_ != nullptr) {
                CFRelease(format_);
            }
            if (!temporary_.empty()) {
                std::error_code error;
                std::filesystem::remove(temporary_, error);
            }
        }
    }

    Result<void> start() {
        @autoreleasepool {
            target_ = path_from_utf8(config_.path);
            temporary_ = temporary_beside(target_, ".mp4");
            NSURL* url = [NSURL fileURLWithFileSystemRepresentation:temporary_.c_str()
                                                        isDirectory:NO
                                                      relativeToURL:nil];
            NSError* error = nil;
            writer_ = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
            if (writer_ == nil) {
                return make_error(describe(error, "cannot create the video"));
            }
            writer_.shouldOptimizeForNetworkUse = YES;

            NSDictionary* settings = @{
                AVVideoCodecKey : AVVideoCodecTypeH264,
                AVVideoWidthKey : @(config_.width),
                AVVideoHeightKey : @(config_.height),
                AVVideoColorPropertiesKey : @{
                    AVVideoColorPrimariesKey : AVVideoColorPrimaries_ITU_R_709_2,
                    AVVideoTransferFunctionKey : AVVideoTransferFunction_ITU_R_709_2,
                    AVVideoYCbCrMatrixKey : AVVideoYCbCrMatrix_ITU_R_709_2,
                },
                AVVideoCompressionPropertiesKey : @{
                    AVVideoAverageBitRateKey : @(bit_rate_for(config_)),
                    AVVideoProfileLevelKey : AVVideoProfileLevelH264HighAutoLevel,
                    AVVideoExpectedSourceFrameRateKey : @(config_.fps),
                    AVVideoMaxKeyFrameIntervalKey : @(config_.fps * 2),
                },
            };
            if (![writer_ canApplyOutputSettings:settings forMediaType:AVMediaTypeVideo]) {
                return make_error("the system cannot encode this size");
            }
            video_ = [[AVAssetWriterInput alloc] initWithMediaType:AVMediaTypeVideo outputSettings:settings];
            video_.expectsMediaDataInRealTime = NO;
            NSDictionary* attributes = @{
                (__bridge NSString*)kCVPixelBufferPixelFormatTypeKey : @(kCVPixelFormatType_32BGRA),
                (__bridge NSString*)kCVPixelBufferWidthKey : @(config_.width),
                (__bridge NSString*)kCVPixelBufferHeightKey : @(config_.height),
                (__bridge NSString*)kCVPixelBufferIOSurfacePropertiesKey : @{},
            };
            adaptor_ = [[AVAssetWriterInputPixelBufferAdaptor alloc] initWithAssetWriterInput:video_
                                                                  sourcePixelBufferAttributes:attributes];
            if (![writer_ canAddInput:video_]) {
                return make_error("the system cannot write this video");
            }
            [writer_ addInput:video_];

            if (config_.sample_rate != 0) {
                NSDictionary* sound_settings = @{
                    AVFormatIDKey : @(kAudioFormatMPEG4AAC),
                    AVSampleRateKey : @(config_.sample_rate),
                    AVNumberOfChannelsKey : @2,
                    AVEncoderBitRateKey : @192000,
                };
                audio_ = [[AVAssetWriterInput alloc] initWithMediaType:AVMediaTypeAudio
                                                        outputSettings:sound_settings];
                audio_.expectsMediaDataInRealTime = NO;
                if (![writer_ canAddInput:audio_]) {
                    return make_error("the system cannot write this sound");
                }
                [writer_ addInput:audio_];

                AudioStreamBasicDescription pcm = {};
                pcm.mSampleRate = static_cast<Float64>(config_.sample_rate);
                pcm.mFormatID = kAudioFormatLinearPCM;
                pcm.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
                pcm.mBytesPerPacket = 8;
                pcm.mFramesPerPacket = 1;
                pcm.mBytesPerFrame = 8;
                pcm.mChannelsPerFrame = 2;
                pcm.mBitsPerChannel = 32;
                if (CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &pcm, 0, nullptr, 0, nullptr, nullptr,
                                                   &format_) != noErr) {
                    return make_error("cannot describe the sound");
                }
            }

            if (![writer_ startWriting]) {
                return make_error(describe(writer_.error, "cannot start the video"));
            }
            [writer_ startSessionAtSourceTime:kCMTimeZero];
            if (adaptor_.pixelBufferPool == nullptr) {
                return make_error("the system gave no picture buffers");
            }
            return {};
        }
    }

    Result<void> picture(std::span<const std::uint8_t> rgba) override {
        @autoreleasepool {
            if (auto ready = check_open(); !ready) {
                return ready;
            }
            if (auto size = check_picture(config_, rgba.size()); !size) {
                return size;
            }
            CVPixelBufferRef buffer = nullptr;
            if (CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, adaptor_.pixelBufferPool, &buffer) !=
                    kCVReturnSuccess ||
                buffer == nullptr) {
                return fail("no memory for a picture");
            }
            if (CVPixelBufferLockBaseAddress(buffer, 0) != kCVReturnSuccess) {
                CVPixelBufferRelease(buffer);
                return fail("cannot fill a picture");
            }
            auto* base = static_cast<std::uint8_t*>(CVPixelBufferGetBaseAddress(buffer));
            const std::size_t stride = CVPixelBufferGetBytesPerRow(buffer);
            const std::size_t width = config_.width;
            for (std::size_t y = 0; y < config_.height; ++y) {
                const std::uint8_t* from = rgba.data() + y * width * 4;
                std::uint8_t* to = base + y * stride;
                for (std::size_t x = 0; x < width; ++x, from += 4, to += 4) {
                    to[0] = from[2];
                    to[1] = from[1];
                    to[2] = from[0];
                    to[3] = 255;
                }
            }
            CVPixelBufferUnlockBaseAddress(buffer, 0);
            CVBufferSetAttachment(buffer, kCVImageBufferColorPrimariesKey,
                                  kCVImageBufferColorPrimaries_ITU_R_709_2,
                                  kCVAttachmentMode_ShouldPropagate);
            CVBufferSetAttachment(buffer, kCVImageBufferTransferFunctionKey,
                                  kCVImageBufferTransferFunction_ITU_R_709_2,
                                  kCVAttachmentMode_ShouldPropagate);
            CVBufferSetAttachment(buffer, kCVImageBufferYCbCrMatrixKey, kCVImageBufferYCbCrMatrix_ITU_R_709_2,
                                  kCVAttachmentMode_ShouldPropagate);
            pictures_.push_back(buffer);
            ++fed_pictures_;
            return pump();
        }
    }

    Result<void> sound(std::span<const float> samples) override {
        @autoreleasepool {
            if (auto ready = check_open(); !ready) {
                return ready;
            }
            if (auto size = check_sound(config_, samples.size()); !size) {
                return size;
            }
            if (samples.empty()) {
                return {};
            }
            const std::size_t bytes = samples.size() * sizeof(float);
            const std::uint64_t frames = samples.size() / 2;
            CMBlockBufferRef block = nullptr;
            if (CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault,
                                                   nullptr, 0, bytes, kCMBlockBufferAssureMemoryNowFlag,
                                                   &block) != kCMBlockBufferNoErr) {
                return fail("no memory for the sound");
            }
            CMSampleBufferRef buffer = nullptr;
            const bool made =
                CMBlockBufferReplaceDataBytes(samples.data(), block, 0, bytes) == kCMBlockBufferNoErr &&
                CMAudioSampleBufferCreateReadyWithPacketDescriptions(
                    kCFAllocatorDefault, block, format_, static_cast<CMItemCount>(frames),
                    CMTimeMake(static_cast<std::int64_t>(fed_samples_),
                               static_cast<std::int32_t>(config_.sample_rate)),
                    nullptr, &buffer) == noErr;
            CFRelease(block);
            if (!made) {
                return fail("cannot pass on the sound");
            }
            sounds_.push_back({buffer, fed_samples_, frames});
            fed_samples_ += frames;
            return pump();
        }
    }

    Result<void> finish() override {
        @autoreleasepool {
            if (auto ready = check_open(); !ready) {
                return ready;
            }
            if (fed_pictures_ == 0) {
                return fail("the film has no pictures");
            }
            // An input with nothing left is closed, which lets the other go on.
            bool video_closed = false;
            bool audio_closed = audio_ == nil;
            auto progress = Clock::now();
            while (!video_closed || !audio_closed) {
                if (!video_closed && pictures_.empty()) {
                    [video_ markAsFinished];
                    video_closed = true;
                    continue;
                }
                if (!audio_closed && sounds_.empty()) {
                    [audio_ markAsFinished];
                    audio_closed = true;
                    continue;
                }
                const auto moved = append_ready();
                if (!moved) {
                    return fail(moved.error().message);
                }
                if (*moved) {
                    progress = Clock::now();
                    continue;
                }
                if (writer_.status != AVAssetWriterStatusWriting) {
                    return fail(describe(writer_.error, "the video failed"));
                }
                if (Clock::now() - progress > std::chrono::seconds(60)) {
                    return fail("the video encoder stopped");
                }
                [NSThread sleepForTimeInterval:0.002];
            }
            CMTime end =
                CMTimeMake(static_cast<std::int64_t>(fed_pictures_), static_cast<std::int32_t>(config_.fps));
            if (fed_samples_ != 0) {
                const CMTime sound_end = CMTimeMake(static_cast<std::int64_t>(fed_samples_),
                                                    static_cast<std::int32_t>(config_.sample_rate));
                end = CMTimeMaximum(end, sound_end);
            }
            [writer_ endSessionAtSourceTime:end];
            dispatch_semaphore_t done = dispatch_semaphore_create(0);
            [writer_ finishWritingWithCompletionHandler:^{
              dispatch_semaphore_signal(done);
            }];
            const dispatch_time_t limit =
                dispatch_time(DISPATCH_TIME_NOW, static_cast<std::int64_t>(900 * NSEC_PER_SEC));
            if (dispatch_semaphore_wait(done, limit) != 0) {
                return fail("the video was not finished in time");
            }
            if (writer_.status != AVAssetWriterStatusCompleted) {
                return fail(describe(writer_.error, "cannot finish the video"));
            }
            if (auto renamed = move_over(temporary_, target_); !renamed) {
                return fail(renamed.error().message);
            }
            temporary_.clear();
            finished_ = true;
            return {};
        }
    }

  private:
    // Appends at most one picture and one piece of sound. True if anything went.
    Result<bool> append_ready() {
        bool moved = false;
        if (!pictures_.empty() && video_.readyForMoreMediaData) {
            CVPixelBufferRef buffer = pictures_.front();
            const CMTime time = CMTimeMake(static_cast<std::int64_t>(written_pictures_),
                                           static_cast<std::int32_t>(config_.fps));
            if (![adaptor_ appendPixelBuffer:buffer withPresentationTime:time]) {
                return make_error(describe(writer_.error, "cannot write a picture"));
            }
            CVPixelBufferRelease(buffer);
            pictures_.pop_front();
            ++written_pictures_;
            moved = true;
        }
        if (!sounds_.empty() && audio_.readyForMoreMediaData) {
            CMSampleBufferRef buffer = sounds_.front().buffer;
            if (![audio_ appendSampleBuffer:buffer]) {
                return make_error(describe(writer_.error, "cannot write the sound"));
            }
            CFRelease(buffer);
            sounds_.pop_front();
            moved = true;
        }
        return moved;
    }

    // Writes what can be written. Waits only while a queue is long, and briefly: the writer may be
    // waiting for the other kind, which only the caller can bring.
    Result<void> pump() {
        const auto start_time = Clock::now();
        for (;;) {
            const auto moved = append_ready();
            if (!moved) {
                return fail(moved.error().message);
            }
            if (*moved) {
                continue;
            }
            if (writer_.status != AVAssetWriterStatusWriting) {
                return fail(describe(writer_.error, "the video failed"));
            }
            const std::uint64_t waiting_sound = sounds_.empty() ? 0 : fed_samples_ - sounds_.front().first;
            const std::uint64_t second = config_.sample_rate;
            if (pictures_.size() <= 4 && waiting_sound <= 2 * second) {
                return {};
            }
            const bool full = pictures_.size() > hard_limit_ || waiting_sound > 120 * second;
            const auto waited = Clock::now() - start_time;
            if (!full && waited > std::chrono::milliseconds(100)) {
                return {};
            }
            if (waited > std::chrono::seconds(30)) {
                return fail("picture and sound are too far apart, or the encoder stopped");
            }
            [NSThread sleepForTimeInterval:0.001];
        }
    }

    Result<void> check_open() const {
        if (finished_) {
            return make_error("the film is already finished");
        }
        if (!failure_.empty()) {
            return make_error(failure_);
        }
        return {};
    }

    Error fail(const std::string& message) {
        failure_ = message;
        return make_error(message);
    }

    VideoConfig config_;
    std::filesystem::path target_;
    std::filesystem::path temporary_;
    AVAssetWriter* writer_ = nil;
    AVAssetWriterInput* video_ = nil;
    AVAssetWriterInput* audio_ = nil;
    AVAssetWriterInputPixelBufferAdaptor* adaptor_ = nil;
    CMAudioFormatDescriptionRef format_ = nullptr;
    std::deque<CVPixelBufferRef> pictures_;
    std::deque<QueuedSound> sounds_;
    std::size_t hard_limit_ = 16;
    std::uint64_t fed_pictures_ = 0;
    std::uint64_t written_pictures_ = 0;
    std::uint64_t fed_samples_ = 0;
    std::string failure_;
    bool finished_ = false;
};

} // namespace

bool system_available() {
    return true;
}

Result<std::unique_ptr<VideoWriter>> open_system(const VideoConfig& config) {
    auto writer = std::make_unique<AssetWriter>(config);
    if (auto started = writer->start(); !started) {
        return started.error();
    }
    return std::unique_ptr<VideoWriter>(std::move(writer));
}

} // namespace oe::drivers::video
