// Request-body handling for the upload endpoints (http_upload.c): the
// multipart parser behind POST /api/upload and /api/display_image, the raw
// body receiver, and the name and path checks the image routes apply.

#include <gtest/gtest.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <fstream>
#include <string>
#include <vector>

extern "C" {
#include "http_upload.h"
}

namespace
{

// A scripted entry that serves the body's next bytes instead of an error
const int kServeData = 1 << 30;

// A request body served the way httpd_req_recv would: at most `chunk` bytes
// per read, with scripted timeouts and a failure after `fail_after` bytes.
struct Body {
    std::string data;
    size_t pos = 0;
    size_t chunk = 1 << 20;
    // Before each read, the next entry (if any) is returned instead of data
    std::deque<int> scripted;
    size_t fail_after = std::string::npos;
    int reads = 0;
};

int BodyRecv(void *ctx, char *buf, size_t len)
{
    Body *b = static_cast<Body *>(ctx);
    b->reads++;
    if (!b->scripted.empty()) {
        int r = b->scripted.front();
        b->scripted.pop_front();
        if (r != kServeData) {
            return r;
        }
    }
    if (b->pos >= b->fail_after) {
        return -1;
    }
    size_t n = std::min({len, b->chunk, b->data.size() - b->pos});
    if (b->fail_after != std::string::npos) {
        n = std::min(n, b->fail_after - b->pos);
    }
    if (n == 0) {
        return 0;
    }
    memcpy(buf, b->data.data() + b->pos, n);
    b->pos += n;
    return static_cast<int>(n);
}

std::string ReadFile(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool Exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

const char *kBoundary = "XyZ123boundary";
const std::string kContentType = std::string("multipart/form-data; boundary=") + kBoundary;

struct Part {
    std::string name;
    std::string filename;  // empty: a plain field
    std::string data;
};

// A body as browsers send it: each part's data followed by CRLF and the
// next delimiter, closed with the final "--boundary--".
std::string Multipart(const std::vector<Part> &parts)
{
    std::string out;
    for (const Part &p : parts) {
        out += std::string("--") + kBoundary + "\r\n";
        out += "Content-Disposition: form-data; name=\"" + p.name + "\"";
        if (!p.filename.empty()) {
            out += "; filename=\"" + p.filename + "\"";
        }
        out += "\r\nContent-Type: application/octet-stream\r\n\r\n";
        out += p.data;
        out += "\r\n";
    }
    out += std::string("--") + kBoundary + "--\r\n";
    return out;
}

std::string Bytes(size_t n, unsigned seed)
{
    std::string s(n, '\0');
    unsigned x = seed;
    for (size_t i = 0; i < n; i++) {
        x = x * 1103515245u + 12345u;
        s[i] = static_cast<char>(x >> 16);
    }
    return s;
}

// Files can't grow past `bytes` while this lives, as on a full storage:
// writes past it fail (EFBIG) instead of raising SIGXFSZ
class FileSizeCap
{
   public:
    explicit FileSizeCap(rlim_t bytes)
    {
        getrlimit(RLIMIT_FSIZE, &saved_);
        old_handler_ = signal(SIGXFSZ, SIG_IGN);
        rlimit cap = saved_;
        cap.rlim_cur = bytes;
        setrlimit(RLIMIT_FSIZE, &cap);
    }
    ~FileSizeCap()
    {
        setrlimit(RLIMIT_FSIZE, &saved_);
        signal(SIGXFSZ, old_handler_);
    }

   private:
    rlimit saved_{};
    void (*old_handler_)(int) = nullptr;
};

class HttpUploadTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        std::string tmpl = ::testing::TempDir() + "http_upload_XXXXXX";
        std::vector<char> buf(tmpl.begin(), tmpl.end());
        buf.push_back('\0');
        ASSERT_NE(mkdtemp(buf.data()), nullptr);
        dir_ = buf.data();
    }

    void TearDown() override
    {
        std::string cmd = "rm -rf '" + dir_ + "'";
        system(cmd.c_str());
    }

    bool Parse(Body &body, const char *content_type = kContentType.c_str(),
               bool require_png = false)
    {
        return http_upload_parse_multipart(BodyRecv, &body, static_cast<int>(body.data.size()),
                                           content_type, dir_.c_str(), "img.tmp", "thumb.tmp",
                                           &result_, require_png, &err_);
    }

    std::string ImagePath() const
    {
        return dir_ + "/img.tmp";
    }
    std::string ThumbPath() const
    {
        return dir_ + "/thumb.tmp";
    }

    std::string dir_;
    multipart_result_t result_{};
    http_upload_error_t err_{};
};

// --- multipart --------------------------------------------------------------

TEST_F(HttpUploadTest, MultipartWritesImageAndThumbnailParts)
{
    Body body;
    body.data = Multipart({{"image", "photo.png", "PNGDATA"}, {"thumbnail", "t.jpg", "JPGDATA"}});
    ASSERT_TRUE(Parse(body)) << err_.message;
    EXPECT_TRUE(result_.has_image);
    EXPECT_TRUE(result_.has_thumbnail);
    EXPECT_STREQ(result_.original_filename, "photo.png");
    EXPECT_EQ(result_.image_path, ImagePath());
    EXPECT_EQ(result_.thumbnail_path, ThumbPath());
    // The CRLF before each boundary is part of the delimiter, not the file
    EXPECT_EQ(ReadFile(ImagePath()), "PNGDATA");
    EXPECT_EQ(ReadFile(ThumbPath()), "JPGDATA");
    EXPECT_EQ(err_.status, HTTP_UPLOAD_OK);
}

// Whatever sizes the socket hands the body over in -- one byte at a time,
// headers or the delimiter split across reads -- the files come out the same.
TEST_F(HttpUploadTest, MultipartIsIndependentOfReadSizes)
{
    const std::string image = Bytes(20000, 1);
    const std::string thumb = Bytes(3000, 2);
    for (size_t chunk : {1u, 2u, 3u, 7u, 13u, 64u, 511u, 2047u, 2048u, 4096u, 100000u}) {
        SCOPED_TRACE(chunk);
        Body body;
        body.data = Multipart({{"image", "a.png", image}, {"thumbnail", "a.jpg", thumb}});
        body.chunk = chunk;
        ASSERT_TRUE(Parse(body)) << err_.message;
        EXPECT_EQ(ReadFile(ImagePath()), image);
        EXPECT_EQ(ReadFile(ThumbPath()), thumb);
    }
}

// Only the CRLF that belongs to the delimiter goes: a file whose own data ends
// in CRLF keeps it, however the body is split across reads.
TEST_F(HttpUploadTest, MultipartKeepsTheFilesOwnTrailingCrlf)
{
    for (size_t chunk : {1u, 2u, 3u, 2048u, 100000u}) {
        SCOPED_TRACE(chunk);
        Body body;
        body.data = Multipart({{"image", "a.png", "LINE\r\n"}, {"thumbnail", "a.jpg", "\r\n"}});
        body.chunk = chunk;
        ASSERT_TRUE(Parse(body)) << err_.message;
        EXPECT_EQ(ReadFile(ImagePath()), "LINE\r\n");
        EXPECT_EQ(ReadFile(ThumbPath()), "\r\n");
    }
}

// Data that looks like the start of a delimiter, or like part headers, is
// still file data.
TEST_F(HttpUploadTest, MultipartKeepsDelimiterLookalikesInData)
{
    const std::string tricky = std::string("--XyZ123boundar") + "\r\n\r\n--XyZ" + "\r\n--" +
                               std::string(5000, '-') + "name=\"thumbnail\"";
    for (size_t chunk : {1u, 5u, 2048u, 100000u}) {
        SCOPED_TRACE(chunk);
        Body body;
        body.data = Multipart({{"image", "a.png", tricky}});
        body.chunk = chunk;
        ASSERT_TRUE(Parse(body)) << err_.message;
        EXPECT_EQ(ReadFile(ImagePath()), tricky);
        EXPECT_FALSE(result_.has_thumbnail);
    }
}

TEST_F(HttpUploadTest, MultipartBoundaryEndsAtParameterSeparatorOrLineEnd)
{
    for (const std::string &ct :
         {kContentType + "; charset=utf-8", kContentType + "\r\n", kContentType + "\n"}) {
        SCOPED_TRACE(ct);
        Body body;
        body.data = Multipart({{"image", "a.png", "DATA"}});
        ASSERT_TRUE(Parse(body, ct.c_str())) << err_.message;
        EXPECT_EQ(ReadFile(ImagePath()), "DATA");
    }
}

TEST_F(HttpUploadTest, MultipartIgnoresPlainFieldsAndUnknownFiles)
{
    Body body;
    body.data = Multipart(
        {{"album", "", "Holiday"}, {"other", "x.bin", "IGNORED"}, {"image", "p.png", "IMG"}});
    ASSERT_TRUE(Parse(body)) << err_.message;
    EXPECT_TRUE(result_.has_image);
    EXPECT_FALSE(result_.has_thumbnail);
    EXPECT_EQ(ReadFile(ImagePath()), "IMG");
    EXPECT_FALSE(Exists(dir_ + "/x.bin"));
}

TEST_F(HttpUploadTest, MultipartWithoutImageReportsNoFiles)
{
    Body body;
    body.data = Multipart({{"thumbnail", "t.jpg", "T"}});
    ASSERT_TRUE(Parse(body));
    EXPECT_FALSE(result_.has_image);
    EXPECT_TRUE(result_.has_thumbnail);
}

// Content-Disposition parameters can come in any order: "name" is matched as
// its own parameter, not as the end of "filename"
TEST_F(HttpUploadTest, MultipartFilenameBeforeName)
{
    Body body;
    body.data = std::string("--") + kBoundary +
                "\r\nContent-Disposition: form-data; filename=\"a.png\"; name=\"image\"\r\n\r\n" +
                "IMG\r\n--" + kBoundary +
                "\r\nContent-Disposition: form-data;filename=\"t.jpg\";name=\"thumbnail\"\r\n\r\n" +
                "THUMB\r\n--" + kBoundary + "--\r\n";
    ASSERT_TRUE(Parse(body));
    ASSERT_TRUE(result_.has_image);
    EXPECT_STREQ(result_.original_filename, "a.png");
    EXPECT_EQ(ReadFile(ImagePath()), "IMG");
    ASSERT_TRUE(result_.has_thumbnail);
    EXPECT_EQ(ReadFile(ThumbPath()), "THUMB");
}

TEST_F(HttpUploadTest, MultipartWithoutClosingDelimiterKeepsTheRest)
{
    Body body;
    body.data = std::string("--") + kBoundary +
                "\r\nContent-Disposition: form-data; name=\"image\"; filename=\"a.png\"\r\n\r\n" +
                "TRUNCATED-BODY";
    ASSERT_TRUE(Parse(body));
    EXPECT_EQ(ReadFile(ImagePath()), "TRUNCATED-BODY");
}

TEST_F(HttpUploadTest, MultipartHeadersThatNeverEndStopTheParse)
{
    Body body;
    body.data = Multipart({{"image", "a.png", "DATA"}});
    // Before the part's headers end: whatever arrived stays unparsed
    body.data = body.data.substr(0, 40);
    ASSERT_TRUE(Parse(body));
    EXPECT_FALSE(result_.has_image);
}

TEST_F(HttpUploadTest, MultipartRefusesOversizedPartHeaders)
{
    Body body;
    body.data = std::string("--") + kBoundary + "\r\nX-Junk: " + std::string(5000, 'a') +
                "\r\n\r\nDATA\r\n--" + kBoundary + "--\r\n";
    EXPECT_FALSE(Parse(body));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
    EXPECT_STREQ(err_.message, "Multipart part headers too large");
}

TEST_F(HttpUploadTest, MultipartNeedsContentTypeWithBoundary)
{
    Body body;
    body.data = Multipart({{"image", "a.png", "DATA"}});
    EXPECT_FALSE(Parse(body, nullptr));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
    EXPECT_STREQ(err_.message, "No Content-Type header");

    EXPECT_FALSE(Parse(body, "multipart/form-data"));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
    EXPECT_STREQ(err_.message, "No boundary found");
    EXPECT_EQ(body.reads, 0);
}

// The album upload takes .png and .epdgz only, in any case
TEST_F(HttpUploadTest, MultipartRequirePngChecksTheImageExtension)
{
    struct Case {
        const char *filename;
        bool accepted;
    } cases[] = {
        {"a.png", true},  {"a.PNG", true}, {"a.epdgz", true},    {"a.EpdGz", true},
        {"a.jpg", false}, {"a", false},    {"a.png.exe", false},
    };
    for (const Case &c : cases) {
        SCOPED_TRACE(c.filename);
        Body body;
        body.data = Multipart({{"image", c.filename, "D"}});
        EXPECT_EQ(Parse(body, kContentType.c_str(), true), c.accepted);
        if (!c.accepted) {
            EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
            EXPECT_STREQ(err_.message, "Only PNG and EPDGZ files are allowed");
        }
    }
}

TEST_F(HttpUploadTest, MultipartWithoutRequirePngTakesAnyImageName)
{
    Body body;
    body.data = Multipart({{"image", "camera.jpeg", "D"}});
    EXPECT_TRUE(Parse(body, kContentType.c_str(), false));
    EXPECT_STREQ(result_.original_filename, "camera.jpeg");
}

TEST_F(HttpUploadTest, MultipartTruncatesOverlongOriginalFilename)
{
    Body body;
    std::string name = std::string(300, 'n') + ".png";
    body.data = Multipart({{"image", name, "D"}});
    ASSERT_TRUE(Parse(body));
    EXPECT_EQ(std::string(result_.original_filename), name.substr(0, 255));
}

TEST_F(HttpUploadTest, MultipartReportsUnwritableDestination)
{
    Body body;
    body.data = Multipart({{"image", "a.png", "D"}});
    bool ok = http_upload_parse_multipart(BodyRecv, &body, static_cast<int>(body.data.size()),
                                          kContentType.c_str(), (dir_ + "/missing").c_str(),
                                          "img.tmp", "thumb.tmp", &result_, false, &err_);
    EXPECT_FALSE(ok);
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Failed to create file");

    body = Body();
    body.data = Multipart({{"thumbnail", "a.jpg", "D"}});
    ok = http_upload_parse_multipart(BodyRecv, &body, static_cast<int>(body.data.size()),
                                     kContentType.c_str(), (dir_ + "/missing").c_str(), "img.tmp",
                                     "thumb.tmp", &result_, false, &err_);
    EXPECT_FALSE(ok);
    EXPECT_STREQ(err_.message, "Failed to create file");
}

// A client that stops sending: the files written so far are removed
TEST_F(HttpUploadTest, MultipartReceiveFailureRemovesPartialFiles)
{
    Body body;
    body.data =
        Multipart({{"thumbnail", "t.jpg", Bytes(3000, 3)}, {"image", "a.png", Bytes(9000, 4)}});
    body.chunk = 512;
    body.fail_after = body.data.size() - 2000;  // inside the image data
    EXPECT_FALSE(Parse(body));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Failed to receive file");
    EXPECT_FALSE(Exists(ImagePath()));
    EXPECT_FALSE(Exists(ThumbPath()));
}

// Storage fills in the image: nothing half-written is left as an album file
TEST_F(HttpUploadTest, MultipartStorageFullRemovesPartialFiles)
{
    Body body;
    body.data =
        Multipart({{"thumbnail", "t.jpg", Bytes(3000, 3)}, {"image", "a.png", Bytes(90000, 4)}});
    body.chunk = 512;
    bool parsed;
    {
        FileSizeCap cap(20000);
        parsed = Parse(body);
    }
    EXPECT_FALSE(parsed);
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Not enough storage for the file");
    EXPECT_FALSE(Exists(ImagePath()));
    EXPECT_FALSE(Exists(ThumbPath()));
}

// The last bytes only reach storage when the part's file is closed
TEST_F(HttpUploadTest, MultipartStorageFullAtTheLastBytesFails)
{
    Body body;
    body.data = Multipart({{"image", "a.png", Bytes(300, 4)}});
    bool parsed;
    {
        FileSizeCap cap(100);
        parsed = Parse(body);
    }
    EXPECT_FALSE(parsed);
    EXPECT_STREQ(err_.message, "Not enough storage for the file");
    EXPECT_FALSE(Exists(ImagePath()));
}

// Up to UPLOAD_MAX_IDLE_TIMEOUTS - 1 timeouts in a row are waited out; the
// count starts over after every read that brings data
TEST_F(HttpUploadTest, MultipartWaitsOutIdleTimeoutsBelowTheLimit)
{
    Body body;
    body.data = Multipart({{"image", "a.png", "DATA"}});
    for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS - 1; i++) {
        body.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
    }
    ASSERT_TRUE(Parse(body)) << err_.message;
    EXPECT_EQ(ReadFile(ImagePath()), "DATA");
}

// The idle count is per stall, not per upload: a client that pauses often,
// but never for too long, gets through
TEST_F(HttpUploadTest, MultipartIdleCountStartsOverAfterData)
{
    Body body;
    body.data = Multipart({{"image", "a.png", Bytes(6000, 7)}});
    body.chunk = 1000;
    for (int stall = 0; stall < 3; stall++) {
        for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS - 1; i++) {
            body.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
        }
        body.scripted.push_back(kServeData);
    }
    ASSERT_TRUE(Parse(body)) << err_.message;
    EXPECT_EQ(ReadFile(ImagePath()), Bytes(6000, 7));
}

TEST_F(HttpUploadTest, RawBodyIdleCountStartsOverAfterData)
{
    Body body;
    body.data = Bytes(5000, 8);
    body.chunk = 1000;
    for (int stall = 0; stall < 3; stall++) {
        for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS - 1; i++) {
            body.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
        }
        body.scripted.push_back(kServeData);
    }
    std::string dest = dir_ + "/raw.tmp";
    ASSERT_TRUE(http_upload_receive_raw(BodyRecv, &body, body.data.size(), dest.c_str(), &err_))
        << err_.message;
    EXPECT_EQ(ReadFile(dest), body.data);
}

TEST_F(HttpUploadTest, MultipartGivesUpAfterTooManyIdleTimeouts)
{
    Body body;
    body.data = Multipart({{"image", "a.png", "DATA"}});
    for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS; i++) {
        body.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
    }
    EXPECT_FALSE(Parse(body));
    EXPECT_STREQ(err_.message, "Failed to receive file");
    EXPECT_EQ(body.reads, UPLOAD_MAX_IDLE_TIMEOUTS);
}

// --- raw body ---------------------------------------------------------------

TEST_F(HttpUploadTest, RawBodyIsWrittenWhole)
{
    const std::string data = Bytes(10000, 5);
    for (size_t chunk : {1u, 100u, 4096u, 100000u}) {
        SCOPED_TRACE(chunk);
        Body body;
        body.data = data;
        body.chunk = chunk;
        std::string dest = dir_ + "/raw.tmp";
        ASSERT_TRUE(http_upload_receive_raw(BodyRecv, &body, data.size(), dest.c_str(), &err_));
        EXPECT_EQ(ReadFile(dest), data);
    }
}

TEST_F(HttpUploadTest, RawBodyReplacesAnOlderFile)
{
    std::string dest = dir_ + "/raw.tmp";
    std::ofstream(dest) << "an older and much longer upload";
    Body body;
    body.data = "new";
    ASSERT_TRUE(http_upload_receive_raw(BodyRecv, &body, 3, dest.c_str(), &err_));
    EXPECT_EQ(ReadFile(dest), "new");
}

TEST_F(HttpUploadTest, RawBodyRefusesEmptyAndOversizedBodies)
{
    Body body;
    std::string dest = dir_ + "/raw.tmp";
    EXPECT_FALSE(http_upload_receive_raw(BodyRecv, &body, 0, dest.c_str(), &err_));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
    EXPECT_STREQ(err_.message, "Empty request body");

    EXPECT_FALSE(
        http_upload_receive_raw(BodyRecv, &body, UPLOAD_MAX_RAW_SIZE + 1, dest.c_str(), &err_));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_BAD_REQUEST);
    EXPECT_STREQ(err_.message,
                 "File too large: 5120 KB (max: 5120 KB). Please compress or resize your image.");
    EXPECT_EQ(body.reads, 0);
    EXPECT_FALSE(Exists(dest));
}

TEST_F(HttpUploadTest, RawBodyAcceptsExactlyTheLimit)
{
    Body body;
    body.data = std::string(UPLOAD_MAX_RAW_SIZE, 'x');
    std::string dest = dir_ + "/raw.tmp";
    ASSERT_TRUE(http_upload_receive_raw(BodyRecv, &body, UPLOAD_MAX_RAW_SIZE, dest.c_str(), &err_));
    struct stat st;
    ASSERT_EQ(stat(dest.c_str(), &st), 0);
    EXPECT_EQ(static_cast<size_t>(st.st_size), static_cast<size_t>(UPLOAD_MAX_RAW_SIZE));
}

TEST_F(HttpUploadTest, RawBodyReceiveFailureRemovesTheFile)
{
    Body body;
    body.data = Bytes(9000, 6);
    body.fail_after = 5000;
    std::string dest = dir_ + "/raw.tmp";
    EXPECT_FALSE(http_upload_receive_raw(BodyRecv, &body, body.data.size(), dest.c_str(), &err_));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Failed to receive data");
    EXPECT_FALSE(Exists(dest));
}

TEST_F(HttpUploadTest, RawBodyStorageFullRemovesTheFile)
{
    Body body;
    body.data = Bytes(90000, 6);
    body.chunk = 4096;
    std::string dest = dir_ + "/raw.tmp";
    bool received;
    {
        FileSizeCap cap(20000);
        received = http_upload_receive_raw(BodyRecv, &body, body.data.size(), dest.c_str(), &err_);
    }
    EXPECT_FALSE(received);
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Not enough storage for the file");
    EXPECT_FALSE(Exists(dest));
    EXPECT_LT(body.pos, body.data.size());  // stopped reading once storage was full
}

TEST_F(HttpUploadTest, RawBodyStorageFullAtTheLastBytesFails)
{
    Body body;
    body.data = Bytes(300, 6);
    std::string dest = dir_ + "/raw.tmp";
    bool received;
    {
        FileSizeCap cap(100);
        received = http_upload_receive_raw(BodyRecv, &body, body.data.size(), dest.c_str(), &err_);
    }
    EXPECT_FALSE(received);
    EXPECT_STREQ(err_.message, "Not enough storage for the file");
    EXPECT_FALSE(Exists(dest));
}

TEST_F(HttpUploadTest, RawBodyEndingEarlyFails)
{
    Body body;
    body.data = "short";
    std::string dest = dir_ + "/raw.tmp";
    // Content-Length promised more than the client sends: the read returns 0
    EXPECT_FALSE(http_upload_receive_raw(BodyRecv, &body, 100, dest.c_str(), &err_));
    EXPECT_STREQ(err_.message, "Failed to receive data");
    EXPECT_FALSE(Exists(dest));
}

TEST_F(HttpUploadTest, RawBodyIdleTimeoutLimit)
{
    std::string dest = dir_ + "/raw.tmp";
    Body patient;
    patient.data = "abc";
    for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS - 1; i++) {
        patient.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
    }
    EXPECT_TRUE(http_upload_receive_raw(BodyRecv, &patient, 3, dest.c_str(), &err_));
    EXPECT_EQ(ReadFile(dest), "abc");

    Body stalled;
    stalled.data = "abc";
    for (int i = 0; i < UPLOAD_MAX_IDLE_TIMEOUTS; i++) {
        stalled.scripted.push_back(HTTP_UPLOAD_RECV_TIMEOUT);
    }
    EXPECT_FALSE(http_upload_receive_raw(BodyRecv, &stalled, 3, dest.c_str(), &err_));
    EXPECT_STREQ(err_.message, "Failed to receive data");
}

TEST_F(HttpUploadTest, RawBodyReportsUnwritableDestination)
{
    Body body;
    body.data = "abc";
    std::string dest = dir_ + "/missing/raw.tmp";
    EXPECT_FALSE(http_upload_receive_raw(BodyRecv, &body, 3, dest.c_str(), &err_));
    EXPECT_EQ(err_.status, HTTP_UPLOAD_INTERNAL_ERROR);
    EXPECT_STREQ(err_.message, "Failed to create temporary file");
}

}  // namespace

// --- names and paths ------------------------------------------------------

TEST(HttpUploadUrlDecode, DecodesEscapesAndPlus)
{
    struct Case {
        const char *in;
        const char *out;
    } cases[] = {
        {"Holiday%202024", "Holiday 2024"},
        {"a+b", "a b"},
        {"%2e%2E%2f", "../"},
        {"caf%C3%A9", "caf\xC3\xA9"},
        {"plain", "plain"},
        {"", ""},
        // An escape cut short by the end of the string is kept as text
        {"100%", "100%"},
        {"a%4", "a%4"},
        // So is an escape that isn't two hex digits
        {"a%zzb", "a%zzb"},
        {"a%4zb", "a%4zb"},
        {"%%41", "%A"},
    };
    for (const Case &c : cases) {
        char out[64];
        http_upload_url_decode(out, c.in, sizeof(out));
        EXPECT_STREQ(out, c.out) << c.in;
    }
}

TEST(HttpUploadUrlDecode, StopsAtTheBufferSize)
{
    char out[5];
    http_upload_url_decode(out, "abcdefgh", sizeof(out));
    EXPECT_STREQ(out, "abcd");
    http_upload_url_decode(out, "%41%42%43%44%45", sizeof(out));
    EXPECT_STREQ(out, "ABCD");
}

TEST(HttpUploadPath, RefusesAbsoluteAndParentPaths)
{
    EXPECT_TRUE(http_upload_path_is_safe("Default/a.png"));
    EXPECT_TRUE(http_upload_path_is_safe("a.png"));
    EXPECT_TRUE(http_upload_path_is_safe("a.b/c.png"));
    EXPECT_TRUE(http_upload_path_is_safe(""));
    EXPECT_FALSE(http_upload_path_is_safe(nullptr));
    EXPECT_FALSE(http_upload_path_is_safe("/etc/passwd"));
    EXPECT_FALSE(http_upload_path_is_safe("../x"));
    EXPECT_FALSE(http_upload_path_is_safe("Default/../../x"));
    EXPECT_FALSE(http_upload_path_is_safe("a..b"));
}

TEST(HttpUploadAlbumFileName, SplitsBaseAndPicksExtension)
{
    struct Case {
        const char *original;
        const char *base;
        const char *ext;
    } cases[] = {
        {"photo.png", "photo", ".png"},       {"photo.PNG", "photo", ".png"},
        {"frame.epdgz", "frame", ".epdgz"},   {"frame.EPDGZ", "frame", ".epdgz"},
        {"noext", "noext", ".png"},           {"a.b.png", "a.b", ".png"},
        {"my photo.png", "my photo", ".png"},
    };
    for (const Case &c : cases) {
        char base[120], ext[16];
        ASSERT_TRUE(http_upload_album_file_name(c.original, base, sizeof(base), ext, sizeof(ext)))
            << c.original;
        EXPECT_STREQ(base, c.base) << c.original;
        EXPECT_STREQ(ext, c.ext) << c.original;
    }
}

TEST(HttpUploadAlbumFileName, RefusesNamesThatLeaveTheAlbum)
{
    for (const char *name :
         {"../../x.png", "dir/x.png", "dir\\x.png", ".hidden.png", ".png", "..png", "a..b.png"}) {
        char base[120], ext[16];
        EXPECT_FALSE(http_upload_album_file_name(name, base, sizeof(base), ext, sizeof(ext)))
            << name;
    }
}

TEST(HttpUploadAlbumFileName, TruncatesLongBaseToTheBuffer)
{
    std::string name = std::string(200, 'b') + ".png";
    char base[120], ext[16];
    ASSERT_TRUE(http_upload_album_file_name(name.c_str(), base, sizeof(base), ext, sizeof(ext)));
    EXPECT_EQ(std::string(base), std::string(119, 'b'));

    std::string noext(200, 'c');
    ASSERT_TRUE(http_upload_album_file_name(noext.c_str(), base, sizeof(base), ext, sizeof(ext)));
    EXPECT_EQ(std::string(base), std::string(119, 'c'));
}

TEST(HttpUploadContentType, NamesTheRawUploadFormat)
{
    EXPECT_EQ(http_upload_format_from_content_type("image/png"), IMAGE_FORMAT_PNG);
    EXPECT_EQ(http_upload_format_from_content_type("image/bmp"), IMAGE_FORMAT_BMP);
    EXPECT_EQ(http_upload_format_from_content_type("image/jpeg"), IMAGE_FORMAT_JPG);
    EXPECT_EQ(http_upload_format_from_content_type("image/jpeg; q=1"), IMAGE_FORMAT_JPG);
    EXPECT_EQ(http_upload_format_from_content_type("application/x-epdgz"), IMAGE_FORMAT_EPD_GZ);
    // Generic types leave it to the file's magic bytes
    EXPECT_EQ(http_upload_format_from_content_type("application/octet-stream"),
              IMAGE_FORMAT_UNKNOWN);
    EXPECT_EQ(http_upload_format_from_content_type("image/jpg"), IMAGE_FORMAT_UNKNOWN);
    EXPECT_EQ(http_upload_format_from_content_type(""), IMAGE_FORMAT_UNKNOWN);
}

TEST(HttpUploadContentType, TheFrameAcceptsOnlyFormatsItCanShow)
{
    std::string accept = FRAME_IMAGE_ACCEPT;
    size_t start = 0;
    int types = 0;
    while (start < accept.size()) {
        size_t end = accept.find(',', start);
        std::string type = accept.substr(start, end == std::string::npos ? end : end - start);
        start = end == std::string::npos ? accept.size() : end + 1;
        EXPECT_NE(http_upload_format_from_content_type(type.c_str()), IMAGE_FORMAT_UNKNOWN) << type;
        types++;
    }
    EXPECT_EQ(types, 4);
    // epdgz first, unweighted: the server prefers it
    EXPECT_EQ(accept.rfind("application/x-epdgz,", 0), 0u);
}
