// SPDX-License-Identifier: GPL-3.0-or-later
#include "OverlayServer.h"

#include "AppSettings.h"
#include "DlnaCastController.h"
#include "LibraryModel.h"
#include "LyricsModel.h"
#include "PlaybackController.h"
#include "opus/audio/Tags.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QHostAddress>
#include <QtNetwork/QTcpServer>
#include <QtNetwork/QTcpSocket>

#include <algorithm>
#include <filesystem>

namespace opus::ui {

namespace {

constexpr const char* kObsOverlayHtml = R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Opus OBS Overlay</title>
<style>
  :root { --accent: #fa2d48; }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  html, body {
    width: 100%; height: 100%; background: transparent; overflow: hidden;
    font-family: "Inter", "Segoe UI", "Microsoft YaHei UI", sans-serif;
    -webkit-font-smoothing: antialiased;
  }
  .card {
    display: flex; align-items: center; gap: 16px;
    max-width: 560px; padding: 14px 18px; border-radius: 18px;
    background: rgba(20, 20, 24, 0.78);
    backdrop-filter: blur(22px) saturate(160%);
    -webkit-backdrop-filter: blur(22px) saturate(160%);
    border: 1px solid rgba(255, 255, 255, 0.14);
    box-shadow: 0 12px 32px rgba(0, 0, 0, 0.36);
    color: #f5f5f7;
    opacity: 0; transform: translateY(8px);
    transition: opacity 280ms ease, transform 280ms ease;
  }
  .card.visible { opacity: 1; transform: translateY(0); }
  .cover {
    width: 72px; height: 72px; border-radius: 12px; flex-shrink: 0;
    object-fit: cover; background: rgba(255, 255, 255, 0.08);
    box-shadow: 0 4px 14px rgba(0, 0, 0, 0.35);
  }
  .meta { flex: 1; min-width: 0; display: flex; flex-direction: column; gap: 4px; }
  .title {
    font-size: 17px; font-weight: 600; line-height: 1.25;
    white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
  }
  .sub {
    display: flex; align-items: center; gap: 8px;
    font-size: 13px; color: rgba(245, 245, 247, 0.72);
    white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
  }
  .pill {
    font-size: 11px; font-weight: 600; letter-spacing: 0.02em;
    padding: 2px 7px; border-radius: 999px;
    background: rgba(255, 255, 255, 0.10); color: rgba(245, 245, 247, 0.88);
    flex-shrink: 0;
  }
  .bar {
    height: 4px; width: 100%; border-radius: 999px; margin-top: 4px;
    background: rgba(255, 255, 255, 0.14); overflow: hidden;
  }
  .fill {
    height: 100%; width: 0%; border-radius: 999px;
    background: var(--accent); transition: width 240ms linear;
  }
  .lyric {
    margin-top: 5px; font-size: 13px; font-weight: 500;
    color: rgba(255, 255, 255, 0.92);
    white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
    min-height: 18px;
  }
  .lyric-sub {
    font-size: 11.5px; color: rgba(245, 245, 247, 0.60);
    white-space: nowrap; overflow: hidden; text-overflow: ellipsis;
  }
</style>
</head>
<body>
<div id="card" class="card">
  <img id="cover" class="cover" alt="">
  <div class="meta">
    <div id="title" class="title"></div>
    <div class="sub">
      <span id="artist"></span>
      <span id="fmt" class="pill" style="display:none"></span>
    </div>
    <div class="bar"><div id="fill" class="fill"></div></div>
    <div id="lyric" class="lyric" style="display:none"></div>
    <div id="lyricSub" class="lyric-sub" style="display:none"></div>
  </div>
</div>
<script>
let lastSeq = -1;
async function tick() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    if (!r.ok) return;
    const s = await r.json();
    const card = document.getElementById('card');
    if (!s.hasTrack) { card.classList.remove('visible'); return; }
    card.classList.add('visible');
    if (s.accent) document.documentElement.style.setProperty('--accent', s.accent);
    document.getElementById('title').textContent = s.title || '';
    document.getElementById('artist').textContent = s.artist || '';
    const fmt = document.getElementById('fmt');
    if (s.format) { fmt.textContent = s.format; fmt.style.display = ''; }
    else { fmt.style.display = 'none'; }
    const pct = s.duration > 0 ? Math.max(0, Math.min(100, (s.position / s.duration) * 100)) : 0;
    document.getElementById('fill').style.width = pct.toFixed(2) + '%';
    const lyr = document.getElementById('lyric');
    if (s.lyric) { lyr.textContent = s.lyric; lyr.style.display = ''; }
    else { lyr.style.display = 'none'; }
    const lyrSub = document.getElementById('lyricSub');
    if (s.lyricTranslation) { lyrSub.textContent = s.lyricTranslation; lyrSub.style.display = ''; }
    else { lyrSub.style.display = 'none'; }
    const img = document.getElementById('cover');
    if (s.hasCover) {
      img.style.display = '';
      if (s.coverSeq !== lastSeq) { lastSeq = s.coverSeq; img.src = '/cover?seq=' + s.coverSeq; }
    } else {
      img.style.display = 'none';
    }
  } catch (_) {}
}
tick();
setInterval(tick, 250);
</script>
</body>
</html>
)html";

constexpr const char* kWebRemoteHtml = R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1,user-scalable=no">
<title>Opus Web Remote</title>
<style>
  :root { --accent: #fa2d48; }
  * { box-sizing: border-box; margin: 0; padding: 0; -webkit-tap-highlight-color: transparent; }
  body {
    min-height: 100vh; display: flex; align-items: center; justify-content: center; padding: 20px;
    background: radial-gradient(circle at top, #27272e 0%, #121216 70%);
    color: #f5f5f7; font-family: -apple-system, "Inter", "Segoe UI", sans-serif;
  }
  .shell {
    width: 100%; max-width: 390px; padding: 24px; border-radius: 26px;
    background: rgba(28, 28, 34, 0.86); border: 1px solid rgba(255,255,255,0.12);
    box-shadow: 0 24px 60px rgba(0,0,0,0.48); display: flex; flex-direction: column; gap: 16px;
  }
  .art {
    width: 100%; aspect-ratio: 1; border-radius: 18px; object-fit: cover;
    background: rgba(255,255,255,0.06); box-shadow: 0 12px 32px rgba(0,0,0,0.45);
  }
  .title { font-size: 20px; font-weight: 700; line-height: 1.25; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .artist { font-size: 14px; color: rgba(245,245,247,0.68); margin-top: 2px; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .fmt { display: inline-block; margin-top: 6px; font-size: 11px; padding: 3px 8px; border-radius: 999px; background: rgba(255,255,255,0.09); color: rgba(245,245,247,0.82); }
  .lyric { min-height: 20px; font-size: 13px; color: var(--accent); text-align: center; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; }
  .row { display: flex; align-items: center; justify-content: center; gap: 18px; }
  .times { display: flex; justify-content: space-between; font-size: 11px; color: rgba(245,245,247,0.55); font-variant-numeric: tabular-nums; }
  input[type=range] { width: 100%; accent-color: var(--accent); cursor: pointer; }
  button {
    border: none; cursor: pointer; color: #fff; background: rgba(255,255,255,0.10);
    border-radius: 999px; font-weight: 600; transition: transform 100ms ease, background 150ms ease;
  }
  button:active { transform: scale(0.94); }
  .btn-sm { width: 48px; height: 48px; font-size: 18px; }
  .btn-play { width: 64px; height: 64px; font-size: 24px; background: var(--accent); }
  .speeds { display: flex; gap: 8px; justify-content: center; }
  .chip { padding: 6px 12px; font-size: 12px; border-radius: 10px; }
  .chip.active { background: var(--accent); }
  .pin-bar { display: flex; gap: 8px; align-items: center; font-size: 12px; color: rgba(245,245,247,0.65); }
  .pin-bar input {
    flex: 1; padding: 6px 10px; border-radius: 8px; border: 1px solid rgba(255,255,255,0.16);
    background: rgba(0,0,0,0.28); color: #fff; font-size: 13px;
  }
  .err { font-size: 12px; color: #ff6b81; text-align: center; min-height: 16px; }
</style>
</head>
<body>
<div class="shell">
  <img id="art" class="art" alt="">
  <div>
    <div id="title" class="title">Opus</div>
    <div id="artist" class="artist">Not playing</div>
    <div id="fmt" class="fmt" style="display:none"></div>
  </div>
  <div id="lyric" class="lyric"></div>
  <div>
    <input id="seek" type="range" min="0" max="100" step="0.5" value="0">
    <div class="times"><span id="pos">0:00</span><span id="dur">0:00</span></div>
  </div>
  <div class="row">
    <button class="btn-sm" onclick="cmd('prev')">⏮</button>
    <button id="playBtn" class="btn-play" onclick="cmd('toggle')">▶</button>
    <button class="btn-sm" onclick="cmd('next')">⏭</button>
  </div>
  <div class="row" style="gap:10px">
    <span style="font-size:13px;opacity:.7">🔊</span>
    <input id="vol" type="range" min="0" max="1" step="0.02" value="0.8">
  </div>
  <div class="speeds">
    <button class="chip" data-s="1" onclick="cmd('speed',1)">1.00×</button>
    <button class="chip" data-s="1.15" onclick="cmd('speed',1.15)">1.15×</button>
    <button class="chip" data-s="1.25" onclick="cmd('speed',1.25)">1.25×</button>
    <button class="chip" data-s="1.5" onclick="cmd('speed',1.5)">1.50×</button>
  </div>
  <div class="pin-bar">
    <span>PIN</span>
    <input id="pin" type="password" inputmode="numeric" placeholder="6-digit PIN">
  </div>
  <div id="err" class="err"></div>
  <div style="border-top:1px solid rgba(255,255,255,0.10);padding-top:12px;display:flex;flex-direction:column;gap:8px">
    <div style="display:flex;justify-content:space-between;align-items:center">
      <span style="font-size:13px;font-weight:600">Shared Library</span>
      <a href="/room" style="font-size:12px;color:var(--accent);text-decoration:none">Listen Together →</a>
    </div>
    <div class="pin-bar">
      <input id="q" type="search" placeholder="Search songs, artists, pinyin…">
      <button class="chip" onclick="searchLib()">Go</button>
    </div>
    <div id="libList" style="display:flex;flex-direction:column;gap:6px;max-height:220px;overflow:auto"></div>
    <audio id="localAudio" controls style="width:100%;display:none"></audio>
  </div>
</div>
<script>
const params = new URLSearchParams(location.search);
const pinInput = document.getElementById('pin');
if (params.get('pin')) pinInput.value = params.get('pin');
let lastSeq = -1, seeking = false, volDragging = false;
function fmtTime(s) {
  s = Math.max(0, Math.floor(s || 0));
  return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0');
}
async function searchLib() {
  const err = document.getElementById('err');
  err.textContent = '';
  const q = document.getElementById('q').value.trim();
  const list = document.getElementById('libList');
  try {
    const r = await fetch('/api/library?q=' + encodeURIComponent(q) + '&limit=30', {
      headers: { 'X-Opus-Pin': pinInput.value.trim() }
    });
    if (r.status === 403) { err.textContent = 'Enter valid PIN to browse shared library'; return; }
    if (r.status === 429) { err.textContent = 'Too many wrong PINs. Try again in a few minutes.'; return; }
    const data = await r.json();
    list.innerHTML = '';
    for (const t of (data.tracks || [])) {
      const row = document.createElement('div');
      row.style.cssText = 'display:flex;align-items:center;gap:8px;padding:6px 8px;border-radius:10px;background:rgba(255,255,255,0.06)';
      const info = document.createElement('div');
      info.style.cssText = 'flex:1;min-width:0;font-size:12px';
      info.innerHTML = '<div style="font-weight:600;white-space:nowrap;overflow:hidden;text-overflow:ellipsis"></div><div style="opacity:.65;white-space:nowrap;overflow:hidden;text-overflow:ellipsis"></div>';
      info.children[0].textContent = t.title;
      info.children[1].textContent = t.artist || t.album || '';
      const bPc = document.createElement('button');
      bPc.className = 'chip'; bPc.textContent = 'PC';
      bPc.onclick = () => fetch('/api/play?entry=' + t.index, { method: 'POST', headers: { 'X-Opus-Pin': pinInput.value.trim() } }).then(() => tick());
      const bHere = document.createElement('button');
      bHere.className = 'chip'; bHere.textContent = 'Here';
      bHere.onclick = () => {
        const a = document.getElementById('localAudio');
        a.style.display = '';
        a.src = '/api/stream?entry=' + t.index + '&pin=' + encodeURIComponent(pinInput.value.trim());
        a.play();
      };
      row.append(info, bPc, bHere);
      list.appendChild(row);
    }
  } catch (_) { err.textContent = 'Library error'; }
}
document.getElementById('q').addEventListener('keydown', e => { if (e.key === 'Enter') searchLib(); });
async function cmd(action, val) {
  const err = document.getElementById('err');
  err.textContent = '';
  const q = val !== undefined ? ('?v=' + encodeURIComponent(val)) : '';
  try {
    const r = await fetch('/api/control/' + action + q, {
      method: 'POST', headers: { 'X-Opus-Pin': pinInput.value.trim() }
    });
    if (r.status === 403) err.textContent = 'Invalid or missing PIN';
    else if (r.status === 429) err.textContent = 'Too many wrong PINs. Try again in a few minutes.';
    else if (r.ok) tick();
  } catch (_) { err.textContent = 'Connection error'; }
}
const seekEl = document.getElementById('seek');
seekEl.addEventListener('pointerdown', () => seeking = true);
seekEl.addEventListener('change', () => { seeking = false; cmd('seek', Number(seekEl.value)); });
const volEl = document.getElementById('vol');
volEl.addEventListener('pointerdown', () => volDragging = true);
volEl.addEventListener('change', () => { volDragging = false; cmd('volume', Number(volEl.value)); });
async function tick() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    if (!r.ok) return;
    const s = await r.json();
    if (s.accent) document.documentElement.style.setProperty('--accent', s.accent);
    document.getElementById('title').textContent = s.hasTrack ? (s.title || '') : 'Opus';
    document.getElementById('artist').textContent = s.hasTrack ? (s.artist || '') : 'Not playing';
    const fmt = document.getElementById('fmt');
    if (s.format) { fmt.textContent = s.format; fmt.style.display = ''; } else fmt.style.display = 'none';
    document.getElementById('lyric').textContent = s.lyric || '';
    document.getElementById('playBtn').textContent = s.playing ? '⏸' : '▶';
    if (!seeking) {
      seekEl.max = Math.max(1, s.duration || 1);
      seekEl.value = s.position || 0;
    }
    document.getElementById('pos').textContent = fmtTime(s.position);
    document.getElementById('dur').textContent = fmtTime(s.duration);
    if (!volDragging && s.volume !== undefined) volEl.value = s.volume;
    document.querySelectorAll('.chip').forEach(b => {
      b.classList.toggle('active', Math.abs(Number(b.dataset.s) - (s.speed || 1)) < 0.02);
    });
    const art = document.getElementById('art');
    if (s.hasCover && s.coverSeq !== lastSeq) { lastSeq = s.coverSeq; art.src = '/cover?seq=' + s.coverSeq; }
  } catch (_) {}
}
tick();
setInterval(tick, 400);
</script>
</body>
</html>
)html";

constexpr const char* kListenRoomHtml = R"html(<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>Opus Listen Together Room</title>
<style>
  :root { --accent: #fa2d48; }
  * { box-sizing: border-box; margin: 0; padding: 0; }
  body {
    min-height: 100vh; display: flex; justify-content: center; align-items: center;
    padding: 20px; background: #111116; color: #f5f5f7;
    font-family: "Inter", "Segoe UI", "Microsoft YaHei UI", sans-serif;
  }
  .card {
    width: 100%; max-width: 400px; padding: 24px; border-radius: 26px;
    background: rgba(28, 28, 34, 0.88); border: 1px solid rgba(255,255,255,0.12);
    display: flex; flex-direction: column; gap: 14px; text-align: center;
  }
  .art { width: 100%; aspect-ratio: 1; border-radius: 18px; object-fit: cover; background: rgba(255,255,255,0.06); }
  .title { font-size: 20px; font-weight: 700; }
  .artist { font-size: 14px; opacity: 0.7; }
  .lyric { min-height: 22px; font-size: 14px; color: var(--accent); font-weight: 500; }
  input { padding: 8px 12px; border-radius: 10px; border: 1px solid rgba(255,255,255,0.16); background: rgba(0,0,0,0.3); color: #fff; }
  button { padding: 12px; border: none; border-radius: 14px; background: var(--accent); color: #fff; font-weight: 600; font-size: 15px; cursor: pointer; }
  .status { font-size: 12px; opacity: 0.72; }
</style>
</head>
<body>
<div class="card">
  <img id="art" class="art" alt="">
  <div id="title" class="title">Opus Listen Together</div>
  <div id="artist" class="artist">Waiting for host…</div>
  <div id="lyric" class="lyric"></div>
  <input id="pin" type="password" inputmode="numeric" placeholder="Room PIN (if set)">
  <button id="joinBtn" onclick="toggleSync()">Join Synced Audio</button>
  <audio id="audio" preload="auto"></audio>
  <div id="status" class="status">Ready</div>
</div>
<script>
const p = new URLSearchParams(location.search);
if (p.get('pin')) document.getElementById('pin').value = p.get('pin');
let joined = false, lastCover = -1, lastTrackSeq = -1;
const audio = document.getElementById('audio');
function toggleSync() {
  joined = !joined;
  document.getElementById('joinBtn').textContent = joined ? 'Leave Room' : 'Join Synced Audio';
  if (!joined) { audio.pause(); document.getElementById('status').textContent = 'Left room'; }
  else { lastTrackSeq = -1; syncTick(); }
}
async function syncTick() {
  try {
    const r = await fetch('/api/state', { cache: 'no-store' });
    if (!r.ok) return;
    const s = await r.json();
    if (s.accent) document.documentElement.style.setProperty('--accent', s.accent);
    document.getElementById('title').textContent = s.hasTrack ? s.title : 'Waiting for host…';
    document.getElementById('artist').textContent = s.hasTrack ? s.artist : '';
    document.getElementById('lyric').textContent = s.lyric || '';
    if (s.hasCover && s.coverSeq !== lastCover) { lastCover = s.coverSeq; document.getElementById('art').src = '/cover?seq=' + s.coverSeq; }
    if (!joined || !s.hasTrack) return;
    if (s.trackSeq !== lastTrackSeq) {
      lastTrackSeq = s.trackSeq;
      const pin = document.getElementById('pin').value.trim();
      audio.src = '/api/stream/current?seq=' + s.trackSeq + (pin ? '&pin=' + encodeURIComponent(pin) : '');
      audio.currentTime = s.position || 0;
    }
    audio.playbackRate = Math.max(0.25, Math.min(4.0, s.speed || 1.0));
    if (s.playing) {
      if (audio.paused) await audio.play().catch(() => {});
      if (Math.abs(audio.currentTime - (s.position || 0)) > 0.65) audio.currentTime = s.position || 0;
      document.getElementById('status').textContent = 'Synced · ' + (s.speed || 1).toFixed(2) + '×';
    } else {
      if (!audio.paused) audio.pause();
      document.getElementById('status').textContent = 'Host paused';
    }
  } catch (_) {}
}
syncTick();
setInterval(syncTick, 600);
</script>
</body>
</html>
)html";

QByteArray detectImageMime(const QByteArray& bytes) {
    if (bytes.size() >= 8 && bytes.startsWith("\x89PNG\r\n\x1a\n")) {
        return QByteArrayLiteral("image/png");
    }
    if (bytes.size() >= 12 && bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WEBP") {
        return QByteArrayLiteral("image/webp");
    }
    if (bytes.size() >= 6 && (bytes.startsWith("GIF87a") || bytes.startsWith("GIF89a"))) {
        return QByteArrayLiteral("image/gif");
    }
    return QByteArrayLiteral("image/jpeg");
}

/// Wrong PINs allowed from one address before it is locked out, and for how long.
constexpr int kMaxPinFailures = 10;
constexpr qint64 kPinLockoutMs = 5 * 60 * 1000;

/// The value of header `name` (lower case, without the colon), searched in the header block only.
QByteArray headerValue(const QByteArray& rawRequest, const QByteArray& name) {
    const qsizetype headerEnd = rawRequest.indexOf("\r\n\r\n");
    const QByteArray head = headerEnd >= 0 ? rawRequest.left(headerEnd) : rawRequest;
    const QList<QByteArray> lines = head.split('\n');
    for (qsizetype i = 1; i < lines.size(); ++i) { // line 0 is the request line
        const QByteArray line = lines[i].trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon > 0 && line.left(colon).trimmed().toLower() == name) {
            return line.mid(colon + 1).trimmed();
        }
    }
    return {};
}

/// Only an IP address or a local name ("localhost", a computer name, "*.local") may name this
/// server. A page that rebinds its own public domain to 127.0.0.1 (DNS rebinding) then cannot
/// pass for a same-origin page: public domains always contain a dot and are not ".local".
bool isAllowedHost(const QByteArray& hostHeader) {
    QByteArray name = hostHeader.trimmed().toLower();
    if (name.startsWith('[')) { // [IPv6]:port
        const qsizetype close = name.indexOf(']');
        if (close < 0) {
            return false;
        }
        name = name.mid(1, close - 1);
    } else if (const qsizetype colon = name.lastIndexOf(':'); colon >= 0) {
        name = name.left(colon);
    }
    if (name.isEmpty()) {
        return false;
    }
    if (!name.contains('.') || name.endsWith(".local")) {
        return true;
    }
    QHostAddress address;
    return address.setAddress(QString::fromLatin1(name));
}

/// Compares in time that does not depend on where the inputs first differ.
bool constantTimeEquals(const QByteArray& a, const QByteArray& b) {
    unsigned diff = a.size() == b.size() ? 0u : 1u;
    const qsizetype n = std::max(a.size(), b.size());
    for (qsizetype i = 0; i < n; ++i) {
        const auto x = i < a.size() ? static_cast<unsigned char>(a[i]) : 0u;
        const auto y = i < b.size() ? static_cast<unsigned char>(b[i]) : 0u;
        diff |= static_cast<unsigned>(x ^ y);
    }
    return diff == 0;
}

} // namespace

OverlayServer::OverlayServer(PlaybackController* playback, QObject* lyricsObject, AppSettings* settings,
                             QObject* parent)
    : QObject(parent)
    , m_playback(playback)
    , m_lyrics(qobject_cast<LyricsModel*>(lyricsObject))
    , m_settings(settings) {
    m_stateProvider = [this]() -> StateSnapshot {
        StateSnapshot snap;
        if (!m_playback) {
            return snap;
        }
        snap.hasTrack = m_playback->hasTrack();
        snap.playing = m_playback->playing();
        snap.title = m_playback->title();
        snap.artist = m_playback->artist();
        snap.format = m_playback->formatText();
        snap.positionSeconds = m_playback->position();
        snap.durationSeconds = m_playback->duration();
        snap.speed = m_playback->speed();
        snap.volume = m_playback->volume();
        if (const QColor accent = m_playback->coverAccent(); accent.isValid()) {
            snap.accentHex = accent.name(QColor::HexRgb);
        }
        if (m_lyrics && m_lyrics->hasLyrics() && m_lyrics->synced()) {
            const int idx = m_lyrics->lineIndexAt(snap.positionSeconds);
            if (idx >= 0) {
                const QVariantMap row = m_lyrics->lineAt(idx);
                snap.lyric = row.value(QStringLiteral("text")).toString();
                snap.lyricTranslation = row.value(QStringLiteral("translation")).toString();
            }
        }
        snap.hasCover = !m_cachedCoverBytes.isEmpty();
        snap.coverSeq = m_coverSeq;
        snap.trackSeq = m_trackSeq;
        return snap;
    };
    m_coverProvider = [this]() -> std::pair<QByteArray, QByteArray> {
        return {m_cachedCoverBytes, m_cachedCoverMime};
    };
    m_currentFileProvider = [this]() -> QString {
        return m_playback ? m_playback->currentPath() : QString();
    };
    m_controlHandler = [this](const QString& action, double value) -> bool {
        if (!m_playback) {
            return false;
        }
        if (action == QLatin1String("toggle")) {
            if (m_playback->hasTrack()) {
                m_playback->togglePlay();
            }
            return true;
        }
        if (action == QLatin1String("next")) {
            if (m_playback->hasTrack()) {
                m_playback->next();
            }
            return true;
        }
        if (action == QLatin1String("prev")) {
            if (m_playback->hasTrack()) {
                m_playback->previous();
            }
            return true;
        }
        if (action == QLatin1String("seek")) {
            if (m_playback->hasTrack()) {
                m_playback->seek(value);
            }
            return true;
        }
        if (action == QLatin1String("volume")) {
            m_playback->setVolume(value);
            return true;
        }
        if (action == QLatin1String("speed")) {
            m_playback->setSpeed(value);
            return true;
        }
        return false;
    };

    if (m_playback) {
        connect(m_playback, &PlaybackController::trackChanged, this, [this] {
            ++m_trackSeq;
            refreshCoverCache();
        });
        refreshCoverCache();
    }
    if (m_settings) {
        connect(m_settings, &AppSettings::obsOverlayChanged, this, &OverlayServer::syncWithSettings);
        syncWithSettings();
    }
}

OverlayServer::OverlayServer(StateProvider stateProvider, CoverProvider coverProvider,
                             ControlHandler controlHandler, QObject* parent)
    : QObject(parent)
    , m_stateProvider(std::move(stateProvider))
    , m_coverProvider(std::move(coverProvider))
    , m_controlHandler(std::move(controlHandler)) {}

void OverlayServer::setLibraryModel(LibraryModel* library) {
    m_library = library;
    m_librarySearchProvider = [this](const QString& query, int limit) -> std::vector<SharedTrack> {
        std::vector<SharedTrack> out;
        if (!m_library) {
            return out;
        }
        const int cap = std::clamp(limit, 1, 200);
        if (query.trimmed().isEmpty()) {
            const auto& all = m_library->entries();
            const int n = std::min<int>(static_cast<int>(all.size()), cap);
            out.reserve(static_cast<std::size_t>(n));
            for (int i = 0; i < n; ++i) {
                const auto& e = all[static_cast<std::size_t>(i)];
                out.push_back({i, e.title, e.artist, e.album, e.duration});
            }
            return out;
        }
        const QVariantList hits = m_library->quickSearch(query, cap);
        out.reserve(static_cast<std::size_t>(hits.size()));
        for (const QVariant& v : hits) {
            const QVariantMap m = v.toMap();
            const int idx = m.value(QStringLiteral("entryIndex"), -1).toInt();
            double dur = 0.0;
            if (idx >= 0 && static_cast<std::size_t>(idx) < m_library->entries().size()) {
                dur = m_library->entries()[static_cast<std::size_t>(idx)].duration;
            }
            out.push_back({idx, m.value(QStringLiteral("title")).toString(),
                           m.value(QStringLiteral("artist")).toString(),
                           m.value(QStringLiteral("album")).toString(), dur});
        }
        return out;
    };
    m_trackFileProvider = [this](int entryIndex) -> QString {
        if (!m_library || entryIndex < 0 ||
            static_cast<std::size_t>(entryIndex) >= m_library->entries().size()) {
            return {};
        }
        return m_library->entries()[static_cast<std::size_t>(entryIndex)].path;
    };
    m_playEntryHandler = [this](int entryIndex) -> bool {
        if (!m_playback || !m_library || entryIndex < 0 ||
            static_cast<std::size_t>(entryIndex) >= m_library->entries().size()) {
            return false;
        }
        m_playback->playLibraryEntry(m_library, entryIndex);
        return true;
    };
}

void OverlayServer::setSharedLibraryProviders(LibrarySearchProvider searchProvider,
                                              TrackFileProvider trackFileProvider,
                                              CurrentTrackFileProvider currentFileProvider,
                                              PlayEntryHandler playEntryHandler) {
    m_librarySearchProvider = std::move(searchProvider);
    m_trackFileProvider = std::move(trackFileProvider);
    m_currentFileProvider = std::move(currentFileProvider);
    m_playEntryHandler = std::move(playEntryHandler);
}

OverlayServer::~OverlayServer() {
    stop();
}

void OverlayServer::syncWithSettings() {
    if (!m_settings) {
        return;
    }
    if (!m_settings->obsOverlayEnabled()) {
        stop();
        return;
    }
    const auto desired = static_cast<std::uint16_t>(m_settings->obsOverlayPort());
    const bool allowLan = m_settings->obsOverlayLan();
    const QString pin = m_settings->remotePin();
    if (isRunning() && port() == desired && m_allowLan == allowLan && m_pin == pin) {
        return;
    }
    stop();
    (void)start(desired, allowLan, pin);
}

void OverlayServer::refreshCoverCache() {
    if (!m_playback) {
        return;
    }
    const QUrl artUrl = m_playback->artwork();
    const QString key = artUrl.toString();
    if (key == m_cachedCoverTrack) {
        return;
    }
    m_cachedCoverTrack = key;
    m_cachedCoverBytes.clear();
    m_cachedCoverMime.clear();
    ++m_coverSeq;

    if (artUrl.scheme() != QLatin1String("image") || artUrl.host() != QLatin1String("cover")) {
        return;
    }
    const QUrlQuery query(artUrl);
    const QString filePath = query.queryItemValue(QStringLiteral("path"), QUrl::FullyDecoded);
    const bool embedded = query.queryItemValue(QStringLiteral("embedded")) == QLatin1String("1");
    if (filePath.isEmpty()) {
        return;
    }
    if (embedded) {
        const std::filesystem::path fsPath(filePath.toStdWString());
        if (auto pic = audio::readEmbeddedPicture(fsPath); pic && !pic->empty()) {
            m_cachedCoverBytes =
                QByteArray(reinterpret_cast<const char*>(pic->data()), static_cast<qsizetype>(pic->size()));
            m_cachedCoverMime = detectImageMime(m_cachedCoverBytes);
        }
    } else {
        QFile f(filePath);
        if (f.open(QIODevice::ReadOnly) && f.size() > 0 && f.size() <= 16 * 1024 * 1024) {
            m_cachedCoverBytes = f.readAll();
            m_cachedCoverMime = detectImageMime(m_cachedCoverBytes);
        }
    }
}

bool OverlayServer::start(std::uint16_t port, bool allowLan, const QString& pin) {
    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, &OverlayServer::handleNewConnection);
    }
    if (m_server->isListening()) {
        return true;
    }
    m_allowLan = allowLan;
    m_pin = pin;
    m_pinFailures.clear();
    return m_server->listen(allowLan ? QHostAddress::AnyIPv4 : QHostAddress::LocalHost, port);
}

void OverlayServer::stop() {
    if (m_server && m_server->isListening()) {
        m_server->close();
    }
}

bool OverlayServer::isRunning() const {
    return m_server != nullptr && m_server->isListening();
}

std::uint16_t OverlayServer::port() const {
    return isRunning() ? m_server->serverPort() : 0;
}

QString OverlayServer::url() const {
    if (!isRunning()) {
        return {};
    }
    return QStringLiteral("http://127.0.0.1:%1/").arg(m_server->serverPort());
}

void OverlayServer::handleNewConnection() {
    while (m_server && m_server->hasPendingConnections()) {
        QTcpSocket* socket = m_server->nextPendingConnection();
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, this, [this, socket] {
            if (socket->bytesAvailable() <= 0) {
                return;
            }
            const QByteArray raw = socket->read(8192);
            handleHttpRequest(socket, raw);
        });
    }
}

OverlayServer::PinCheck OverlayServer::checkPin(QTcpSocket* socket, const QByteArray& rawRequest,
                                                const QByteArray& queryPart) {
    const QHostAddress peer = socket->peerAddress();
    if (m_pin.isEmpty()) {
        // Without a PIN only this computer may use the private endpoints, never another device.
        return peer.isLoopback() ? PinCheck::Granted : PinCheck::Denied;
    }
    const QString key = peer.toString();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (const auto it = m_pinFailures.constFind(key); it != m_pinFailures.cend() && it->lockedUntilMs > now) {
        return PinCheck::LockedOut;
    }
    QByteArray provided = headerValue(rawRequest, "x-opus-pin");
    if (provided.isEmpty() && !queryPart.isEmpty()) {
        provided = QUrlQuery(QString::fromUtf8(queryPart))
                       .queryItemValue(QStringLiteral("pin"), QUrl::FullyDecoded)
                       .toUtf8();
    }
    if (constantTimeEquals(provided, m_pin.toUtf8())) {
        m_pinFailures.remove(key);
        return PinCheck::Granted;
    }
    PinFailures& failures = m_pinFailures[key];
    if (++failures.count >= kMaxPinFailures) {
        failures.count = 0;
        failures.lockedUntilMs = now + kPinLockoutMs;
    }
    return PinCheck::Denied;
}

void OverlayServer::writeAudioFileResponse(QTcpSocket* socket, const QByteArray& rawRequest,
                                           const QByteArray& method, const QString& filePath) {
    QFile file(filePath);
    if (filePath.isEmpty() || !file.open(QIODevice::ReadOnly)) {
        writeResponse(socket, 404, "Not Found", QByteArrayLiteral("text/plain; charset=utf-8"),
                      QByteArrayLiteral("Track Not Found"));
        return;
    }
    const qint64 totalSize = file.size();
    qint64 start = 0;
    qint64 end = totalSize > 0 ? totalSize - 1 : 0;
    bool isPartial = false;

    const QRegularExpression rangeRe(QStringLiteral(R"(Range:\s*bytes=(\d*)-(\d*))"),
                                     QRegularExpression::CaseInsensitiveOption);
    const auto match = rangeRe.match(QString::fromLatin1(rawRequest));
    if (match.hasMatch() && totalSize > 0) {
        const QString s1 = match.captured(1);
        const QString s2 = match.captured(2);
        if (!s1.isEmpty()) {
            start = std::clamp<qint64>(s1.toLongLong(), 0, totalSize - 1);
            if (!s2.isEmpty()) {
                end = std::clamp<qint64>(s2.toLongLong(), start, totalSize - 1);
            }
            isPartial = true;
        }
    }

    const qint64 contentLen = totalSize > 0 ? (end - start + 1) : 0;
    const QString mime = DlnaCastController::mimeTypeForFile(filePath);
    QByteArray header;
    if (isPartial) {
        header = "HTTP/1.1 206 Partial Content\r\n"
                 "Content-Range: bytes " +
                 QByteArray::number(start) + "-" + QByteArray::number(end) + "/" +
                 QByteArray::number(totalSize) + "\r\n";
    } else {
        header = "HTTP/1.1 200 OK\r\n";
    }
    header += "Content-Type: " + mime.toLatin1() +
              "\r\nAccept-Ranges: bytes\r\n"
              "Cache-Control: no-store\r\nContent-Length: " +
              QByteArray::number(contentLen) + "\r\nConnection: close\r\n\r\n";
    socket->write(header);

    if (method == "GET" && contentLen > 0) {
        file.seek(start);
        qint64 remaining = contentLen;
        constexpr qint64 kChunk = 65536;
        while (remaining > 0 && socket->state() == QAbstractSocket::ConnectedState) {
            const QByteArray chunk = file.read(std::min(remaining, kChunk));
            if (chunk.isEmpty()) {
                break;
            }
            socket->write(chunk);
            remaining -= chunk.size();
        }
    }
    socket->flush();
    socket->disconnectFromHost();
}

void OverlayServer::handleHttpRequest(QTcpSocket* socket, const QByteArray& rawRequest) {
    const qsizetype lineEnd = rawRequest.indexOf("\r\n");
    const QByteArray requestLine = lineEnd >= 0 ? rawRequest.left(lineEnd) : rawRequest;
    const QList<QByteArray> parts = requestLine.split(' ');
    if (parts.size() < 2) {
        writeResponse(socket, 400, "Bad Request", QByteArrayLiteral("text/plain; charset=utf-8"),
                      QByteArrayLiteral("Bad Request"));
        return;
    }
    const QByteArray method = parts[0];
    QByteArray target = parts[1];
    QByteArray queryPart;
    if (const qsizetype q = target.indexOf('?'); q >= 0) {
        queryPart = target.mid(q + 1);
        target = target.left(q);
    }

    const QByteArray host = headerValue(rawRequest, "host");
    if (!host.isEmpty() && !isAllowedHost(host)) {
        writeResponse(socket, 403, "Forbidden", QByteArrayLiteral("text/plain; charset=utf-8"),
                      QByteArrayLiteral("Forbidden"));
        return;
    }
    // The now-playing data is meant for overlays, which may live on any origin. Everything else
    // (library, streams, controls, the pages that use them) answers only its own pages: a web
    // page elsewhere must not be able to call it from the user's browser.
    const bool publicData = target == "/api/state" || target == "/cover";
    if (method == "OPTIONS") {
        QByteArray resp("HTTP/1.1 204 No Content\r\n");
        if (publicData) {
            resp += "Access-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, OPTIONS\r\n";
        }
        resp += "Connection: close\r\n\r\n";
        socket->write(resp);
        socket->disconnectFromHost();
        return;
    }
    if (const QByteArray origin = headerValue(rawRequest, "origin").toLower();
        !publicData && !origin.isEmpty() && origin != "http://" + host.toLower()) {
        writeResponse(socket, 403, "Forbidden", QByteArrayLiteral("text/plain; charset=utf-8"),
                      QByteArrayLiteral("Forbidden"));
        return;
    }

    // Answers a request to a private endpoint that did not pass checkPin(); true when it did.
    const auto pinOk = [&](bool json) {
        const PinCheck check = checkPin(socket, rawRequest, queryPart);
        if (check == PinCheck::Granted) {
            return true;
        }
        const bool locked = check == PinCheck::LockedOut;
        if (json) {
            writeResponse(socket, locked ? 429 : 403, locked ? "Too Many Requests" : "Forbidden",
                          QByteArrayLiteral("application/json; charset=utf-8"),
                          locked ? QByteArrayLiteral("{\"ok\":false,\"error\":\"too_many_attempts\"}")
                                 : QByteArrayLiteral("{\"ok\":false,\"error\":\"invalid_pin\"}"));
        } else {
            writeResponse(socket, locked ? 429 : 403, locked ? "Too Many Requests" : "Forbidden",
                          QByteArrayLiteral("text/plain; charset=utf-8"),
                          locked ? QByteArrayLiteral("Too many wrong PINs, try again later")
                                 : QByteArrayLiteral("Invalid PIN"));
        }
        return false;
    };

    if (method == "POST" && target.startsWith("/api/control/")) {
        if (!pinOk(true)) {
            return;
        }
        const QString action = QString::fromUtf8(target.mid(13));
        const QUrlQuery qq(QString::fromUtf8(queryPart));
        const double value = qq.queryItemValue(QStringLiteral("v")).toDouble();
        const bool ok = m_controlHandler && m_controlHandler(action, value);
        if (!ok) {
            writeResponse(socket, 404, "Not Found", QByteArrayLiteral("application/json; charset=utf-8"),
                          QByteArrayLiteral("{\"ok\":false}"));
            return;
        }
        writeResponse(socket, 200, "OK", QByteArrayLiteral("application/json; charset=utf-8"),
                      QByteArrayLiteral("{\"ok\":true}"));
        return;
    }

    if (method == "POST" && target == "/api/play") {
        if (!pinOk(true)) {
            return;
        }
        const QUrlQuery qq(QString::fromUtf8(queryPart));
        bool okInt = false;
        const int entry = qq.queryItemValue(QStringLiteral("entry")).toInt(&okInt);
        const bool ok = okInt && m_playEntryHandler && m_playEntryHandler(entry);
        writeResponse(socket, ok ? 200 : 404, ok ? "OK" : "Not Found",
                      QByteArrayLiteral("application/json; charset=utf-8"),
                      ok ? QByteArrayLiteral("{\"ok\":true}") : QByteArrayLiteral("{\"ok\":false}"));
        return;
    }

    if (method != "GET" && method != "HEAD") {
        writeResponse(socket, 405, "Method Not Allowed", QByteArrayLiteral("text/plain; charset=utf-8"),
                      QByteArrayLiteral("Method Not Allowed"));
        return;
    }

    if (target == "/" || target == "/index.html") {
        writeResponse(socket, 200, "OK", QByteArrayLiteral("text/html; charset=utf-8"),
                      QByteArray(kObsOverlayHtml));
        return;
    }

    if (target == "/remote" || target == "/remote/") {
        writeResponse(socket, 200, "OK", QByteArrayLiteral("text/html; charset=utf-8"),
                      QByteArray(kWebRemoteHtml));
        return;
    }

    if (target == "/room" || target == "/room/") {
        writeResponse(socket, 200, "OK", QByteArrayLiteral("text/html; charset=utf-8"),
                      QByteArray(kListenRoomHtml));
        return;
    }

    if (target == "/api/library") {
        if (!pinOk(true)) {
            return;
        }
        const QUrlQuery qq(QString::fromUtf8(queryPart));
        const QString qText = qq.queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
        const int limit = std::clamp(qq.queryItemValue(QStringLiteral("limit")).toInt(), 1, 200);
        const auto rows = m_librarySearchProvider ? m_librarySearchProvider(qText, limit > 0 ? limit : 50)
                                                  : std::vector<SharedTrack>{};
        QJsonArray arr;
        for (const SharedTrack& t : rows) {
            arr.append(QJsonObject{{QStringLiteral("index"), t.entryIndex},
                                   {QStringLiteral("title"), t.title},
                                   {QStringLiteral("artist"), t.artist},
                                   {QStringLiteral("album"), t.album},
                                   {QStringLiteral("duration"), t.durationSeconds}});
        }
        QJsonObject out{{QStringLiteral("ok"), true}, {QStringLiteral("tracks"), arr}};
        writeResponse(socket, 200, "OK", QByteArrayLiteral("application/json; charset=utf-8"),
                      QJsonDocument(out).toJson(QJsonDocument::Compact));
        return;
    }

    if (target == "/api/stream") {
        if (!pinOk(false)) {
            return;
        }
        const QUrlQuery qq(QString::fromUtf8(queryPart));
        bool okInt = false;
        const int entry = qq.queryItemValue(QStringLiteral("entry")).toInt(&okInt);
        const QString filePath = (okInt && m_trackFileProvider) ? m_trackFileProvider(entry) : QString();
        writeAudioFileResponse(socket, rawRequest, method, filePath);
        return;
    }

    if (target == "/api/stream/current") {
        if (!pinOk(false)) {
            return;
        }
        const QString filePath = m_currentFileProvider ? m_currentFileProvider() : QString();
        writeAudioFileResponse(socket, rawRequest, method, filePath);
        return;
    }

    if (target == "/api/state") {
        const StateSnapshot s = m_stateProvider ? m_stateProvider() : StateSnapshot{};
        QJsonObject obj;
        obj.insert(QStringLiteral("hasTrack"), s.hasTrack);
        obj.insert(QStringLiteral("playing"), s.playing);
        obj.insert(QStringLiteral("title"), s.title);
        obj.insert(QStringLiteral("artist"), s.artist);
        obj.insert(QStringLiteral("format"), s.format);
        obj.insert(QStringLiteral("position"), s.positionSeconds);
        obj.insert(QStringLiteral("duration"), s.durationSeconds);
        obj.insert(QStringLiteral("speed"), s.speed);
        obj.insert(QStringLiteral("volume"), s.volume);
        obj.insert(QStringLiteral("accent"), s.accentHex);
        obj.insert(QStringLiteral("lyric"), s.lyric);
        obj.insert(QStringLiteral("lyricTranslation"), s.lyricTranslation);
        obj.insert(QStringLiteral("hasCover"), s.hasCover);
        obj.insert(QStringLiteral("coverSeq"), static_cast<qint64>(s.coverSeq));
        obj.insert(QStringLiteral("trackSeq"), static_cast<qint64>(s.trackSeq));
        writeResponse(socket, 200, "OK", QByteArrayLiteral("application/json; charset=utf-8"),
                      QJsonDocument(obj).toJson(QJsonDocument::Compact), true);
        return;
    }

    if (target == "/cover") {
        const auto [bytes, mime] = m_coverProvider ? m_coverProvider() : std::pair<QByteArray, QByteArray>{};
        if (bytes.isEmpty()) {
            writeResponse(socket, 404, "Not Found", QByteArrayLiteral("text/plain; charset=utf-8"),
                          QByteArrayLiteral("No Cover"), true);
            return;
        }
        writeResponse(socket, 200, "OK", mime.isEmpty() ? QByteArrayLiteral("image/jpeg") : mime, bytes,
                      true);
        return;
    }

    writeResponse(socket, 404, "Not Found", QByteArrayLiteral("text/plain; charset=utf-8"),
                  QByteArrayLiteral("Not Found"));
}

void OverlayServer::writeResponse(QTcpSocket* socket, int statusCode, const char* statusText,
                                  const QByteArray& contentType, const QByteArray& body, bool crossOrigin) {
    QByteArray header;
    header.reserve(256);
    header.append("HTTP/1.1 ");
    header.append(QByteArray::number(statusCode));
    header.append(' ');
    header.append(statusText);
    header.append("\r\nContent-Type: ");
    header.append(contentType);
    header.append("\r\nContent-Length: ");
    header.append(QByteArray::number(body.size()));
    if (crossOrigin) {
        header.append("\r\nAccess-Control-Allow-Origin: *");
    }
    header.append("\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n");
    socket->write(header);
    socket->write(body);
    socket->disconnectFromHost();
}

} // namespace opus::ui
