// Cutscene video playback (local, 2026-12-02, Nick: "Play the video").
//
// The game plays its cutscenes (dlc\cutscene01.mp4 and others: H.264 1280x720 with AAC mono 48 kHz) through Java:
// ScorpioJavaUtils.displayVideo(path, flags) puts a MediaPlayer on a full-screen surface over the game, and when it
// ends calls the native ScorpioJNI.videoCompleteCallback(true), which continues the quest script. The port had no
// Java, so the game waited forever on a black screen (Nick's game, 2026-12-02 22:55). This is the MediaPlayer:
// Windows Media Foundation decodes the file, XAudio2 plays its sound, and the host draws each frame over the game's
// (Window::DrawVideo). Audio is the clock when there is any.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace arc {

class VideoPlayer {
 public:
  VideoPlayer();
  ~VideoPlayer();
  // Opens a host path, decodes the sound in full and starts playing. False (with a reason) when the file cannot be
  // opened or has no video stream.
  bool Open(const std::string& path, std::string* err);
  // Advances to the current play position. The frame to show is then frame() (top row first, BGRX, width() * 4
  // bytes a row); fresh is set when it changed since the last call. False once the video has ended.
  bool Update(bool* fresh);
  void Stop();
  const uint8_t* frame() const { return frame_.empty() ? nullptr : frame_.data(); }
  int width() const { return width_; }
  int height() const { return height_; }
  double position() const;  // seconds
  double duration() const { return duration_; }

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
  std::vector<uint8_t> frame_;
  int width_ = 0, height_ = 0;
  double duration_ = 0;
};

}  // namespace arc
