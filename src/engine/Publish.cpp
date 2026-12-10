#include "Publish.h"

#include <cstring>
#include "NetVideo.h"

#include <cmath>
#include <QJsonArray>
#include <QtGlobal>
#include <algorithm>

QString publishKindName(PublishKind k)
{
    switch (k) {
    case PublishKind::Ndi: return QStringLiteral("NDI");
    case PublishKind::Omt: return QStringLiteral("OMT");
    case PublishKind::Syphon: return QStringLiteral("Syphon");
    case PublishKind::Spout: return QStringLiteral("Spout");
    case PublishKind::DeckLink: return QStringLiteral("DeckLink");
    }
    return {};
}

static const char *kKeys[kPublishKindCount] = {"ndi", "omt", "syphon", "spout", "decklink"};

bool PublishSettings::operator==(const PublishSettings &o) const
{
    for (int i = 0; i < kPublishKindCount; ++i)
        if (targets[i] != o.targets[i]) return false;
    return omtQuality == o.omtQuality && libraryFolder == o.libraryFolder && decklinkMode == o.decklinkMode;
}

QJsonObject PublishSettings::toJson() const
{
    QJsonObject o;
    for (int i = 0; i < kPublishKindCount; ++i)
        o[kKeys[i]] = QJsonObject{{"enable", targets[i].enabled}, {"name", targets[i].name}};
    o["omt_quality"] = omtQuality;
    if (!libraryFolder.isEmpty()) o["library_folder"] = libraryFolder;
    if (!decklinkMode.isEmpty()) o["decklink_mode"] = decklinkMode;
    return o;
}

PublishSettings PublishSettings::fromJson(const QJsonObject &o)
{
    PublishSettings s;
    for (int i = 0; i < kPublishKindCount; ++i) {
        const QJsonObject t = o.value(kKeys[i]).toObject();
        s.targets[i].enabled = t.value("enable").toBool(false);
        if (i == int(PublishKind::DeckLink)) { // a port, none: the first one
            s.targets[i].name = t.value("name").toString();
            continue;
        }
        s.targets[i].name = t.value("name").toString(QStringLiteral("NyxMap"));
        if (s.targets[i].name.trimmed().isEmpty()) s.targets[i].name = QStringLiteral("NyxMap");
    }
    s.omtQuality = o.value("omt_quality").toInt(0);
    s.libraryFolder = o.value("library_folder").toString();
    s.decklinkMode = o.value("decklink_mode").toString();
    return s;
}

bool publishCompiledIn(PublishKind k)
{
    switch (k) {
    case PublishKind::Ndi:
    case PublishKind::Omt: return true;
#ifdef NYXMAP_HAS_SYPHON
    case PublishKind::Syphon: return true;
#endif
#ifdef NYXMAP_HAS_SPOUT
    case PublishKind::Spout: return true;
#endif
#ifdef NYXMAP_HAS_DECKLINK
    case PublishKind::DeckLink: return true;
#endif
    default: return false;
    }
}

#ifndef NYXMAP_HAS_SYPHON
std::unique_ptr<GpuPublisher> createSyphonPublisher() { return nullptr; }
#endif
#ifndef NYXMAP_HAS_SPOUT
std::unique_ptr<GpuPublisher> createSpoutPublisher() { return nullptr; }
#endif

// ---------------------------------------------------------------------------
// Send thread
// ---------------------------------------------------------------------------

CpuSendThread::CpuSendThread()
{
    for (CpuFrame &f : m_pool) m_free.push_back(&f);
    m_thread = std::thread(&CpuSendThread::run, this);
}

CpuSendThread::~CpuSendThread()
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_quit = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) m_thread.join();
}

CpuFrame *CpuSendThread::acquire()
{
    std::lock_guard<std::mutex> lk(m_mutex);
    if (!m_free.empty()) {
        CpuFrame *f = m_free.back();
        m_free.pop_back();
        return f;
    }
    // The send thread is lagging: replace the pending frame rather than wait.
    CpuFrame *f = m_pending;
    m_pending = nullptr;
    return f;
}

void CpuSendThread::submit(CpuFrame *f)
{
    if (!f) return;
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_pending) m_free.push_back(m_pending);
        m_pending = f;
    }
    m_cv.notify_all();
}

void CpuSendThread::lend(const LentFrame &f)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        if (m_lent) m_returned |= 1u << m_lent->token; // not copied yet: the newer picture takes its place
        m_lent = f;
    }
    m_cv.notify_all();
}

unsigned CpuSendThread::takeReturned()
{
    std::lock_guard<std::mutex> lk(m_mutex);
    const unsigned returned = m_returned;
    m_returned = 0;
    return returned;
}

void CpuSendThread::recall()
{
    std::unique_lock<std::mutex> lk(m_mutex);
    if (m_lent) {
        m_returned |= 1u << m_lent->token;
        m_lent.reset();
    }
    m_idle.wait(lk, [&] { return !m_copying; });
}

void CpuSendThread::setPublishers(std::vector<std::shared_ptr<CpuPublisher>> pubs)
{
    {
        std::lock_guard<std::mutex> lk(m_mutex);
        m_active = !pubs.empty();
        m_next = std::move(pubs);
        m_changed = true;
    }
    m_cv.notify_all();
}

void CpuSendThread::run()
{
    std::unique_lock<std::mutex> lk(m_mutex);
    for (;;) {
        m_cv.wait(lk, [&] { return m_quit || m_changed || m_pending || m_lent; });
        if (m_quit) break;
        if (m_changed) {
            // Old publishers are destroyed here, before their last buffer is reused. The ones kept may still read
            // it (NDI's asynchronous send, until its next send): they let it go first.
            auto old = std::move(m_pubs);
            m_pubs = std::move(m_next);
            m_next.clear();
            m_changed = false;
            std::vector<std::shared_ptr<CpuPublisher>> kept;
            for (const auto &p : m_pubs)
                if (std::find(old.begin(), old.end(), p) != old.end()) kept.push_back(p);
            lk.unlock();
            old.clear();
            for (auto &p : kept) p->flush();
            kept.clear();
            lk.lock();
            if (m_inflight) {
                m_free.push_back(m_inflight);
                m_inflight = nullptr;
            }
            continue;
        }
        if (m_lent) {
            // The picture copied out of the GPU's buffer here, not in the render thread; it then waits its turn as
            // the pending frame (in place of an older one not sent yet)
            const LentFrame lent = *m_lent;
            m_lent.reset();
            m_copying = true;
            CpuFrame *copy = nullptr;
            if (!m_free.empty()) {
                copy = m_free.back();
                m_free.pop_back();
            } else {
                copy = m_pending;
                m_pending = nullptr;
            }
            lk.unlock();
            if (copy) {
                copy->bgra.resize(lent.bytes);
                std::memcpy(copy->bgra.data(), lent.data, lent.bytes);
                copy->width = lent.width;
                copy->height = lent.height;
                copy->stride = lent.stride;
                copy->timestamp100ns = lent.timestamp100ns;
                copy->fpsN = lent.fpsN;
                copy->fpsD = lent.fpsD;
                copy->timecode = lent.timecode;
            }
            lk.lock();
            m_copying = false;
            m_returned |= 1u << lent.token;
            m_idle.notify_all();
            if (copy) {
                if (m_pending) m_free.push_back(m_pending);
                m_pending = copy;
            }
            continue;
        }
        CpuFrame *f = m_pending;
        m_pending = nullptr;
        auto pubs = m_pubs;
        lk.unlock();
        for (auto &p : pubs) p->send(*f);
        ++m_sent;
        pubs.clear();
        lk.lock();
        if (m_inflight) m_free.push_back(m_inflight);
        m_inflight = f;
    }
    auto old = std::move(m_pubs);
    m_next.clear();
    lk.unlock();
    old.clear();
}

// ---------------------------------------------------------------------------
// NDI and OMT (pxs-av)
// ---------------------------------------------------------------------------

QString ndiLibraryPath(const QString &extra) { return QString::fromStdString(pxs::av::ndi::locate(loadOptions(extra))); }
QString omtLibraryPath(const QString &extra) { return QString::fromStdString(pxs::av::omt::locate(loadOptions(extra))); }

// A read-back picture as pxs-av sends it
static pxs::av::VideoFrame netFrame(const CpuFrame &f, pxs::av::PixelFormat format)
{
    pxs::av::VideoFrame v;
    v.data = f.bgra.data();
    v.width = f.width;
    v.height = f.height;
    v.stride = f.stride;
    v.format = format;
    v.fpsN = f.fpsN;
    v.fpsD = f.fpsD;
    v.timestamp = f.timestamp100ns;
    return v;
}

class NetPublisher : public CpuPublisher
{
public:
    explicit NetPublisher(PublishKind kind) : m_kind(kind) {}
    bool start(const QString &name, const PublishSettings &s, QString *err) override
    {
        pxs::av::SenderOptions o;
        o.name = name.toStdString();
        o.load = loadOptions(s.libraryFolder);
        o.async = true; // NDI: the buffer stays valid until the next send, or flush() (handled by CpuSendThread)
        o.quality = s.omtQuality;
        std::string error;
        m_send = m_kind == PublishKind::Ndi ? pxs::av::ndi::createSender(o, &error) : pxs::av::omt::createSender(o, &error);
        if (!m_send && err) *err = QString::fromStdString(error);
        return m_send != nullptr;
    }
    void send(const CpuFrame &f) override
    {
        // OMT: BGRX, the picture sent without its alpha
        pxs::av::VideoFrame v = netFrame(f, m_kind == PublishKind::Ndi ? pxs::av::PixelFormat::Bgra : pxs::av::PixelFormat::Bgrx);
        // ATC, over NDI: the picture's timecode, in 100 ns from midnight; else NDI makes one
        if (m_kind == PublishKind::Ndi && f.timecode) v.timecode = int64_t(std::llround(f.timecode->toSeconds() * 1e7));
        m_send->send(v);
        if ((++m_count % 30) == 1) m_receivers = m_send->receivers();
    }
    void flush() override
    {
        if (m_send) m_send->flush();
    }

private:
    const PublishKind m_kind;
    std::unique_ptr<pxs::av::VideoSender> m_send;
    unsigned m_count = 0;
};

std::unique_ptr<CpuPublisher> createNdiPublisher() { return std::make_unique<NetPublisher>(PublishKind::Ndi); }
std::unique_ptr<CpuPublisher> createOmtPublisher() { return std::make_unique<NetPublisher>(PublishKind::Omt); }

// ---------------------------------------------------------------------------

class TapPublisher : public CpuPublisher
{
public:
    explicit TapPublisher(std::function<void(const CpuFrame &)> fn) : m_fn(std::move(fn)) {}
    bool start(const QString &, const PublishSettings &, QString *) override { return true; }
    void send(const CpuFrame &f) override { m_fn(f); }

private:
    std::function<void(const CpuFrame &)> m_fn;
};

std::unique_ptr<CpuPublisher> createTapPublisher(std::function<void(const CpuFrame &)> fn)
{
    return std::make_unique<TapPublisher>(std::move(fn));
}
