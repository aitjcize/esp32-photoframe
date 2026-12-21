// The chime after a new picture: when to play it, the WAV files it reads and
// the built-in tone.

#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" {
#include "chime_policy.h"
#include "chime_tone.h"
#include "wav_header.h"
}

TEST(ChimeHeader, AcceptsTheUsualYes)
{
    for (const char *v : {"1", "true", "TRUE", "Yes", "on", " 1 ", "\t1"}) {
        EXPECT_TRUE(chime_header_requests(v)) << v;
    }
    for (const char *v : {"", "0", "false", "no", "off", "11", "1x", "yess", " "}) {
        EXPECT_FALSE(chime_header_requests(v)) << v;
    }
    EXPECT_FALSE(chime_header_requests(nullptr));
}

TEST(ChimeShouldPlay, NeedsTheRequestARedrawAndVolume)
{
    EXPECT_TRUE(chime_should_play(true, true, 70));
    EXPECT_TRUE(chime_should_play(true, true, 1));
    EXPECT_FALSE(chime_should_play(false, true, 70));  // an ordinary photo
    EXPECT_FALSE(chime_should_play(true, false, 70));  // a 304 or a failed decode
    EXPECT_FALSE(chime_should_play(true, true, 0));    // volume 0 turns it off
    EXPECT_FALSE(chime_should_play(true, true, -5));
}

TEST(ChimeVolume, Clamps)
{
    EXPECT_EQ(chime_volume_clamp(-1), 0);
    EXPECT_EQ(chime_volume_clamp(0), 0);
    EXPECT_EQ(chime_volume_clamp(70), 70);
    EXPECT_EQ(chime_volume_clamp(100), 100);
    EXPECT_EQ(chime_volume_clamp(250), 100);
}

namespace
{

void put16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(v & 0xFF);
    b.push_back(v >> 8);
}

void put32(std::vector<uint8_t> &b, uint32_t v)
{
    for (int i = 0; i < 4; i++) {
        b.push_back((v >> (8 * i)) & 0xFF);
    }
}

void chunk(std::vector<uint8_t> &b, const char *id, const std::vector<uint8_t> &body)
{
    b.insert(b.end(), id, id + 4);
    put32(b, body.size());
    b.insert(b.end(), body.begin(), body.end());
    if (body.size() & 1) {
        b.push_back(0);
    }
}

std::vector<uint8_t> fmt(uint16_t format, uint16_t channels, uint32_t rate, uint16_t bits)
{
    std::vector<uint8_t> f;
    put16(f, format);
    put16(f, channels);
    put32(f, rate);
    put32(f, rate * channels * bits / 8);
    put16(f, channels * bits / 8);
    put16(f, bits);
    return f;
}

std::vector<uint8_t> wav(const std::vector<uint8_t> &fmt_body, size_t data_bytes,
                         const std::vector<uint8_t> &extra = {})
{
    std::vector<uint8_t> body(4, 0);
    std::memcpy(body.data(), "WAVE", 4);
    chunk(body, "fmt ", fmt_body);
    if (!extra.empty()) {
        chunk(body, "LIST", extra);
    }
    chunk(body, "data", std::vector<uint8_t>(data_bytes, 0x11));
    std::vector<uint8_t> file;
    file.insert(file.end(), {'R', 'I', 'F', 'F'});
    put32(file, body.size());
    file.insert(file.end(), body.begin(), body.end());
    return file;
}

}  // namespace

TEST(WavParse, MonoPcm)
{
    auto file = wav(fmt(1, 1, 16000, 16), 3200);
    wav_info_t info{};
    ASSERT_EQ(wav_parse(file.data(), file.size(), 0, &info), WAV_OK);
    EXPECT_EQ(info.sample_rate, 16000u);
    EXPECT_EQ(info.channels, 1);
    EXPECT_EQ(info.data_offset, 44u);
    EXPECT_EQ(info.data_bytes, 3200u);
}

TEST(WavParse, SkipsOtherChunksIncludingOddSized)
{
    auto file = wav(fmt(1, 2, 44100, 16), 400, std::vector<uint8_t>(7, 'x'));
    wav_info_t info{};
    ASSERT_EQ(wav_parse(file.data(), file.size(), 0, &info), WAV_OK);
    EXPECT_EQ(info.channels, 2);
    EXPECT_EQ(info.data_offset, 44u + 8 + 8);  // LIST header + 7 bytes + pad
    EXPECT_EQ(info.data_bytes, 400u);
}

TEST(WavParse, CapsTheLength)
{
    auto file = wav(fmt(1, 2, 8000, 16), 8000 * 4 * 5);  // 5 s of stereo
    wav_info_t info{};
    ASSERT_EQ(wav_parse(file.data(), file.size(), 3000, &info), WAV_OK);
    EXPECT_EQ(info.data_bytes, 8000u * 4 * 3);
}

TEST(WavParse, ATruncatedFilePlaysWholeFramesItHas)
{
    auto file = wav(fmt(1, 2, 16000, 16), 1000);
    file.resize(file.size() - 3);  // 997 bytes of data left
    wav_info_t info{};
    ASSERT_EQ(wav_parse(file.data(), file.size(), 0, &info), WAV_OK);
    EXPECT_EQ(info.data_bytes, 996u);
}

TEST(WavParse, ExtensiblePcm)
{
    auto f = fmt(0xFFFE, 1, 22050, 16);
    put16(f, 22);  // cbSize
    put16(f, 16);  // valid bits
    put32(f, 4);   // channel mask
    put16(f, 1);   // sub-format: PCM
    f.resize(40, 0);
    auto file = wav(f, 100);
    wav_info_t info{};
    EXPECT_EQ(wav_parse(file.data(), file.size(), 0, &info), WAV_OK);
}

TEST(WavParse, RefusesWhatItCantPlay)
{
    wav_info_t info{};
    auto check = [&](std::vector<uint8_t> file) {
        return wav_parse(file.data(), file.size(), 0, &info);
    };
    EXPECT_EQ(check(wav(fmt(3, 1, 16000, 32), 100)), WAV_ERR_FORMAT);  // float
    EXPECT_EQ(check(wav(fmt(1, 1, 16000, 8), 100)), WAV_ERR_FORMAT);
    EXPECT_EQ(check(wav(fmt(1, 1, 16000, 24), 100)), WAV_ERR_FORMAT);
    EXPECT_EQ(check(wav(fmt(1, 3, 16000, 16), 100)), WAV_ERR_FORMAT);
    EXPECT_EQ(check(wav(fmt(1, 1, 96000, 16), 100)), WAV_ERR_FORMAT);
    EXPECT_EQ(check(wav(fmt(1, 1, 4000, 16), 100)), WAV_ERR_FORMAT);
    EXPECT_EQ(check(wav(fmt(1, 1, 16000, 16), 0)), WAV_ERR_NO_DATA);
    EXPECT_EQ(check(wav(fmt(1, 2, 16000, 16), 3)), WAV_ERR_NO_DATA);  // under a frame

    std::vector<uint8_t> riff = {'R', 'I', 'F', 'F', 0, 0, 0, 0, 'A', 'V', 'I', ' '};
    EXPECT_EQ(check(riff), WAV_ERR_NOT_WAV);
    EXPECT_EQ(check({}), WAV_ERR_NOT_WAV);
    EXPECT_EQ(wav_parse(nullptr, 0, 0, &info), WAV_ERR_NOT_WAV);

    auto no_data = wav(fmt(1, 1, 16000, 16), 10);
    no_data.resize(44 - 8);  // the fmt chunk only
    EXPECT_EQ(check(no_data), WAV_ERR_NO_DATA);

    auto broken = wav(fmt(1, 1, 16000, 16), 10, std::vector<uint8_t>(4, 'x'));
    broken[36 + 4] = 0xFF;  // LIST says it runs past the end
    EXPECT_EQ(check(broken), WAV_ERR_NOT_WAV);
}

TEST(WavParse, DataBeforeFmtIsRefused)
{
    std::vector<uint8_t> body = {'W', 'A', 'V', 'E'};
    chunk(body, "data", std::vector<uint8_t>(4, 0));
    chunk(body, "fmt ", fmt(1, 1, 16000, 16));
    std::vector<uint8_t> file = {'R', 'I', 'F', 'F'};
    put32(file, body.size());
    file.insert(file.end(), body.begin(), body.end());
    wav_info_t info{};
    EXPECT_EQ(wav_parse(file.data(), file.size(), 0, &info), WAV_ERR_NO_DATA);
}

TEST(ChimeTone, StartsAndEndsSilentAndStaysUnderHalfScale)
{
    size_t frames = chime_tone_frames(CHIME_TONE_RATE);
    EXPECT_EQ(frames, 24000u);  // 1.5 s
    std::vector<int16_t> pcm(frames);
    chime_tone_render(pcm.data(), frames, CHIME_TONE_RATE);

    EXPECT_EQ(pcm[0], 0);
    EXPECT_LE(std::abs(pcm[frames - 1]), 1);
    int peak = 0;
    for (int16_t s : pcm) {
        peak = std::max(peak, std::abs(static_cast<int>(s)));
    }
    EXPECT_GT(peak, 32767 / 4);  // audible
    EXPECT_LE(peak, 32767 / 2 + 1);
}

TEST(ChimeTone, HasThreeRisingNotes)
{
    // Each note's start is a jump in loudness: compare 10 ms windows
    size_t frames = chime_tone_frames(CHIME_TONE_RATE);
    std::vector<int16_t> pcm(frames);
    chime_tone_render(pcm.data(), frames, CHIME_TONE_RATE);
    auto rms = [&](double from_s) {
        size_t a = static_cast<size_t>(from_s * CHIME_TONE_RATE);
        double sum = 0;
        for (size_t i = a; i < a + 160; i++) {
            sum += static_cast<double>(pcm[i]) * pcm[i];
        }
        return std::sqrt(sum / 160);
    };
    EXPECT_GT(rms(0.17), rms(0.15) * 1.2);  // second note
    EXPECT_GT(rms(0.33), rms(0.31) * 1.1);  // third note
    EXPECT_LT(rms(1.40), rms(0.33) / 10);   // and then it dies away
}
