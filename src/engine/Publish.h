#pragma once
// Output publishing to other software / machines:
//  - Syphon (macOS) and Spout (Windows): GPU texture sharing;
//  - NDI and OMT (Open Media Transport): network. The image is read back from the GPU (asynchronously)
//    then sent by a dedicated thread so it never slows down rendering;
//  - DeckLink (Blackmagic SDI / HDMI cards): the same picture read back, played out by the card on its own clock.
//
// NDI, OMT and the DeckLink driver are loaded at runtime: NyxMap builds and runs without them,
// publishing becomes available as soon as the library is installed on the machine.
//
// This file depends on no graphics header (the Syphon / Spout implementations have their own).

#include <pxs/Timecode.h>

#include <QJsonObject>
#include <QString>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

enum class PublishKind { Ndi = 0, Omt = 1, Syphon = 2, Spout = 3, DeckLink = 4 };
constexpr int kPublishKindCount = 5;
QString publishKindName(PublishKind k);

struct PublishTarget {
    bool enabled = false;
    QString name = QStringLiteral("NyxMap"); // DeckLink: the port's id (decklink::Port), empty for the first one
    bool operator==(const PublishTarget &o) const { return enabled == o.enabled && name == o.name; }
    bool operator!=(const PublishTarget &o) const { return !(*this == o); }
};

struct PublishSettings {
    PublishTarget targets[kPublishKindCount];
    PublishSettings() { targets[int(PublishKind::DeckLink)].name.clear(); } // DeckLink: the first port
    int omtQuality = 0;    // 0 = automatic, 1 = low, 50 = medium, 100 = high
    QString libraryFolder; // additional folder in which to look for the NDI / OMT libraries
    QString decklinkMode;  // DeckLink: its display mode (pxs::av::DisplayMode::key), empty: the picture's size and rate

    PublishTarget &operator[](PublishKind k) { return targets[int(k)]; }
    const PublishTarget &operator[](PublishKind k) const { return targets[int(k)]; }
    bool operator==(const PublishSettings &o) const;
    bool operator!=(const PublishSettings &o) const { return !(*this == o); }
    QJsonObject toJson() const;
    static PublishSettings fromJson(const QJsonObject &o);
};

struct PublishState {
    enum Level { Off, Ok, Error, Unavailable };
    Level level = Off;
    QString text;
    int receivers = -1; // -1 = unknown
};

// Available at compile time (Syphon / Spout) or always (NDI / OMT, loaded at runtime)
bool publishCompiledIn(PublishKind k);

// --- Shared-surface publishing (Syphon, Spout), on the render thread ---------------------------
class QRhi;
class QRhiCommandBuffer;
class QRhiTexture;

class GpuPublisher
{
public:
    virtual ~GpuPublisher() = default;
    virtual bool start(QRhi *rhi, const QString &name, QString *err) = 0;
    // BGRA8, with the origin expected by the receiving API. The texture lives until frameFinished().
    virtual void record(QRhiCommandBuffer *cb, QRhiTexture *texture) = 0;
    virtual void frameFinished(bool success) = 0;
    virtual int receivers() const { return -1; }
};
std::unique_ptr<GpuPublisher> createSyphonPublisher(); // nullptr if not compiled in
std::unique_ptr<GpuPublisher> createSpoutPublisher();  // nullptr if not compiled in

// --- CPU publishing (in the send thread) -------------------------------------------------------
struct CpuFrame {
    std::vector<uint8_t> bgra; // rows top to bottom
    int width = 0, height = 0, stride = 0;
    int64_t timestamp100ns = 0;
    int fpsN = 60, fpsD = 1;
    std::optional<Timecode> timecode; // ATC: the timecode the picture carries (NDI, DeckLink)
};

class CpuPublisher
{
public:
    virtual ~CpuPublisher() = default;
    virtual bool start(const QString &name, const PublishSettings &s, QString *err) = 0;
    virtual void send(const CpuFrame &f) = 0;
    // Done with the last frame sent: an asynchronous sender (NDI) waits until it no longer reads that buffer
    virtual void flush() {}
    int receivers() const { return m_receivers.load(); }
    // Its state as it goes (what it plays, an error found after its start): false to keep the one given at its start
    virtual bool liveState(PublishState *) const { return false; }

protected:
    std::atomic<int> m_receivers{-1};
};
std::unique_ptr<CpuPublisher> createNdiPublisher();
std::unique_ptr<CpuPublisher> createOmtPublisher();
std::unique_ptr<CpuPublisher> createDeckLinkPublisher(); // DeckLink.cpp (nullptr: built without the SDK)
// For tests: receives every frame sent
std::unique_ptr<CpuPublisher> createTapPublisher(std::function<void(const CpuFrame &)> fn);

// A read-back picture still in the buffer the GPU wrote it to (mapped by the render thread), lent to the send thread:
// the send thread copies it, so that the render thread never does, then gives the buffer back
struct LentFrame {
    const uint8_t *data = nullptr; // bgra, rows top to bottom
    size_t bytes = 0;
    int token = 0; // names the buffer (0..31): comes back through takeReturned()
    int width = 0, height = 0, stride = 0;
    int64_t timestamp100ns = 0;
    int fpsN = 60, fpsD = 1;
    std::optional<Timecode> timecode;
};

// Send thread: receives read-back frames and dispatches them to CPU publishers.
// Three rotating buffers: NDI asynchronous send holds a frame until the next send.
class CpuSendThread
{
public:
    CpuSendThread();
    ~CpuSendThread();
    CpuFrame *acquire();          // free buffer (or the pending frame, replaced), never blocks
    void submit(CpuFrame *f);
    // A picture to copy then send. Never blocks: one lent before and not copied yet is replaced (the send thread is
    // late), its buffer given back at once. `data` stays readable until its token comes back
    void lend(const LentFrame &f);
    unsigned takeReturned(); // a bit per token: the buffers the send thread no longer reads, since the last call
    void recall();           // waits until no lent buffer is read: all of them are given back
    void setPublishers(std::vector<std::shared_ptr<CpuPublisher>> pubs); // destroyed in the send thread
    bool hasPublishers() const { return m_active.load(); }
    uint64_t sentFrames() const { return m_sent.load(); }

private:
    void run();
    std::mutex m_mutex;
    std::condition_variable m_cv;
    CpuFrame m_pool[3];
    std::vector<CpuFrame *> m_free;
    CpuFrame *m_pending = nullptr, *m_inflight = nullptr;
    std::vector<std::shared_ptr<CpuPublisher>> m_pubs, m_next;
    bool m_changed = false, m_quit = false;
    std::optional<LentFrame> m_lent; // waiting to be copied
    bool m_copying = false;          // a lent buffer is being read (the lock is not held meanwhile)
    unsigned m_returned = 0;
    std::condition_variable m_idle;  // no lent buffer is being read
    std::atomic<bool> m_active{false};
    std::atomic<uint64_t> m_sent{0};
    std::thread m_thread;
};

// Path of the library found (empty if missing) — for display
QString ndiLibraryPath(const QString &extraFolder);
QString omtLibraryPath(const QString &extraFolder);
