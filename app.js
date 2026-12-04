import { framesFor, openVideo, outputSize, releaseVideo, seek } from './media.js';
import { encodeGif } from './encode.js';

const $ = (id) => document.getElementById(id);
const demoUrl = './assets/alpine-dawn.mp4';
const clamp = (value, min, max) => Math.max(min, Math.min(max, value));
const pad = (value) => String(value).padStart(2, '0');
const clock = (time) => pad(Math.floor(time / 60)) + ':' + pad(Math.floor(time % 60));
const decimal = (value) => value.toLocaleString('ru-RU', { minimumFractionDigits: 1, maximumFractionDigits: 2 });
const plurals = new Intl.PluralRules('ru');
const frameCount = (n) => n + ' ' + ({ one: 'кадр', few: 'кадра', many: 'кадров', other: 'кадра' }[plurals.select(n)]);
const fps = () => Number(document.querySelector('[name="fps"]:checked').value);

let video = $('video');
let clip = null;
let loading = null;
let thumbnails = null;
let exporting = null;
let resultUrl = '';
let playbackFrame = 0;

function notice(message = '') {
  $('notice').textContent = message;
  $('notice').hidden = !message;
}

function interval() {
  return clip.end - clip.start;
}

function renderSettings() {
  if (!clip) return;
  const [width, height] = outputSize(video, Number($('width').value));
  $('output-meta').textContent = width + ' × ' + height + ' · ' + frameCount(framesFor(interval(), fps()));
}

function drawRange() {
  const { start, end, duration } = clip;
  $('strip').style.setProperty('--start', (100 * start / duration) + '%');
  $('strip').style.setProperty('--end', (100 * end / duration) + '%');
  $('clip-duration').textContent = decimal(interval()) + ' с';
  for (const side of ['start', 'end']) {
    const handle = $(side + '-handle');
    const input = $(side + '-value');
    const gap = Math.min(0.1, duration);
    input.value = Number(clip[side].toFixed(3));
    input.min = side === 'start' ? 0 : start + gap;
    input.max = side === 'end' ? duration : end - gap;
    handle.setAttribute('aria-valuemin', side === 'start' ? 0 : start + gap);
    handle.setAttribute('aria-valuemax', side === 'end' ? duration : end - gap);
    handle.setAttribute('aria-valuenow', clip[side]);
    handle.setAttribute('aria-valuetext', decimal(clip[side]) + ' с');
    handle.title = (side === 'start' ? 'Начало' : 'Конец') + ' · ' + decimal(clip[side]) + ' с';
  }
  renderSettings();
}

function setBoundary(side, time) {
  if (!clip || !Number.isFinite(time)) return;
  video.pause();
  const gap = Math.min(0.1, clip.duration);
  const rounded = Math.round(time * 100) / 100;
  clip[side] = side === 'start' ? clamp(rounded, 0, clip.end - gap) : clamp(rounded, clip.start + gap, clip.duration);
  video.currentTime = Math.min(clip[side], Math.max(0, clip.duration - 0.001));
  drawRange();
}

function drawPosition() {
  if (!clip) return;
  const time = video.currentTime;
  $('position').textContent = clock(time);
  $('scrub').value = time;
  $('scrub').style.setProperty('--pos', (100 * time / clip.duration) + '%');
  $('scrub').setAttribute('aria-valuetext', decimal(time) + ' с');
}

function playback() {
  cancelAnimationFrame(playbackFrame);
  if (!clip || video.paused) return;
  if (video.currentTime >= clip.end) {
    if ($('loop').checked) video.currentTime = clip.start;
    else { video.pause(); video.currentTime = clip.end; }
  }
  drawPosition();
  if (!video.paused) playbackFrame = requestAnimationFrame(playback);
}

async function togglePlay() {
  if (!clip) return;
  if (!video.paused) { video.pause(); return; }
  if (video.currentTime < clip.start || video.currentTime >= clip.end - 0.015) video.currentTime = clip.start;
  try { await video.play(); } catch (error) { if (error.name !== 'AbortError') notice('Браузер не смог воспроизвести видео.'); }
}

function bindPlayer(player) {
  const showPlaying = (playing) => {
    if (player !== video) return;
    $('play-icon').setAttribute('href', playing ? '#i-pause' : '#i-play');
    $('play').setAttribute('aria-label', playing ? 'Приостановить' : 'Воспроизвести');
    $('play').title = (playing ? 'Пауза' : 'Воспроизвести') + ' (пробел)';
  };
  player.addEventListener('click', togglePlay);
  player.addEventListener('play', () => { showPlaying(true); playback(); });
  player.addEventListener('pause', () => showPlaying(false));
  player.addEventListener('timeupdate', () => { if (player === video) drawPosition(); });
  player.addEventListener('ended', () => { if (player === video && $('loop').checked) togglePlay(); });
}

async function buildThumbnails(source, signal) {
  let reader;
  try {
    reader = await openVideo(source.url, signal);
    const canvas = document.createElement('canvas');
    canvas.width = 160;
    canvas.height = 90;
    const ctx = canvas.getContext('2d', { alpha: false });
    const scale = Math.max(160 / reader.videoWidth, 90 / reader.videoHeight);
    const w = reader.videoWidth * scale;
    const h = reader.videoHeight * scale;
    for (let index = 0; index < 8; index++) {
      await seek(reader, (index + 0.5) * source.duration / 8, signal);
      ctx.drawImage(reader, (160 - w) / 2, (90 - h) / 2, w, h);
      $('thumbs').children[index].src = canvas.toDataURL('image/jpeg', 0.72);
    }
  } catch {
    // Thumbnail decoding is optional. The video and trim controls still work.
  } finally { if (reader) releaseVideo(reader); }
}

async function loadSource(file) {
  if (exporting) return;
  loading?.abort();
  const controller = new AbortController();
  loading = controller;
  const url = file ? URL.createObjectURL(file) : demoUrl;
  $('convert').disabled = true;
  notice();
  let next;
  try {
    next = await openVideo(url, controller.signal);
    controller.signal.throwIfAborted();
  } catch (error) {
    if (next) releaseVideo(next);
    if (file) URL.revokeObjectURL(url);
    if (loading === controller) {
      loading = null;
      $('convert').disabled = !clip;
      if (!controller.signal.aborted) notice(error.message);
    }
    return;
  }
  thumbnails?.abort();
  cancelAnimationFrame(playbackFrame);
  const previous = clip;
  next.id = 'video';
  video.pause();
  video.replaceWith(next);
  releaseVideo(video);
  video = next;
  if (previous?.file) URL.revokeObjectURL(previous.url);
  clip = { url, file, name: file?.name || 'alpine-dawn.mp4', duration: video.duration, start: 0, end: Math.min(5, video.duration) };
  bindPlayer(video);
  $('play-icon').setAttribute('href', '#i-play');
  $('play').setAttribute('aria-label', 'Воспроизвести');
  $('play').title = 'Воспроизвести (пробел)';
  $('filename').textContent = clip.name;
  $('filename').title = clip.name;
  const extension = clip.name.includes('.') ? clip.name.split('.').pop().toUpperCase() : 'Видео';
  $('filemeta').textContent = extension + ' · ' + video.videoWidth + ' × ' + video.videoHeight + ' · ' + clock(clip.duration);
  $('demo-tag').hidden = !!file;
  $('stage').classList.toggle('is-demo', !file);
  $('scrub').max = clip.duration;
  $('duration').textContent = clock(clip.duration);
  $('ticks').replaceChildren(...Array.from({ length: 5 }, (_, index) => {
    const tick = document.createElement('span');
    const time = clip.duration * index / 4;
    tick.textContent = clip.duration < 4 ? decimal(time) + ' с' : clock(time);
    return tick;
  }));
  $('thumbs').replaceChildren(...Array.from({ length: 8 }, () => {
    const img = new Image();
    img.alt = '';
    if (!file) img.src = './assets/alpine-dawn.jpg';
    return img;
  }));
  thumbnails = new AbortController();
  buildThumbnails(clip, thumbnails.signal);
  drawRange();
  drawPosition();
  loading = null;
  $('convert').disabled = false;
}

for (const side of ['start', 'end']) {
  const handle = $(side + '-handle');
  const input = $(side + '-value');
  input.addEventListener('change', () => {
    if (!clip) return;
    if (Number.isFinite(input.valueAsNumber)) setBoundary(side, input.valueAsNumber);
    else drawRange();
  });
  input.addEventListener('keydown', (event) => { if (event.key === 'Enter') input.blur(); });
  let offset = 0;
  handle.addEventListener('pointerdown', (event) => {
    if (!clip || event.button !== 0) return;
    handle.setPointerCapture(event.pointerId);
    const rect = $('strip').getBoundingClientRect();
    offset = event.clientX - rect.left - clip[side] / clip.duration * rect.width;
  });
  handle.addEventListener('pointermove', (event) => {
    if (!clip || !handle.hasPointerCapture(event.pointerId)) return;
    const rect = $('strip').getBoundingClientRect();
    setBoundary(side, (event.clientX - rect.left - offset) / rect.width * clip.duration);
  });
  handle.addEventListener('keydown', (event) => {
    if (!clip) return;
    const step = event.shiftKey ? 1 : 0.1;
    const targets = { ArrowLeft: clip[side] - step, ArrowRight: clip[side] + step, Home: 0, End: clip.duration };
    if (!(event.key in targets)) return;
    event.preventDefault();
    setBoundary(side, targets[event.key]);
  });
}

$('strip').addEventListener('click', (event) => {
  if (!clip || event.target.closest('.handle')) return;
  const rect = $('strip').getBoundingClientRect();
  video.pause();
  video.currentTime = clamp((event.clientX - rect.left) / rect.width * clip.duration, 0, clip.duration);
});
$('play').addEventListener('click', togglePlay);
$('scrub').addEventListener('input', () => { if (clip) { video.pause(); video.currentTime = Number($('scrub').value); drawPosition(); } });
$('expand').addEventListener('click', async () => {
  try {
    if (document.fullscreenElement) await document.exitFullscreen();
    else if ($('stage').requestFullscreen) await $('stage').requestFullscreen();
    else if (video.webkitEnterFullscreen) video.webkitEnterFullscreen();
    else notice('Этот браузер не поддерживает полноэкранный просмотр.');
  } catch { notice('Браузер не разрешил полноэкранный просмотр.'); }
});
document.addEventListener('keydown', (event) => {
  if (event.code === 'Space' && !event.repeat && !document.querySelector('dialog[open]') && !event.target.closest('input,select,button,a')) {
    event.preventDefault();
    togglePlay();
  }
});
$('upload').addEventListener('click', () => $('file').click());
$('file').addEventListener('change', () => {
  const [file] = $('file').files;
  $('file').value = '';
  if (file) loadSource(file);
});
let dragDepth = 0;
function acceptsDrop(event) {
  return event.dataTransfer.types.includes('Files');
}
window.addEventListener('dragenter', (event) => {
  if (!acceptsDrop(event)) return;
  event.preventDefault();
  dragDepth++;
  if (!document.querySelector('dialog[open]')) $('drop').hidden = false;
});
window.addEventListener('dragover', (event) => { if (acceptsDrop(event)) event.preventDefault(); });
window.addEventListener('dragleave', (event) => {
  if (!acceptsDrop(event)) return;
  dragDepth = Math.max(0, dragDepth - 1);
  if (!dragDepth) $('drop').hidden = true;
});
window.addEventListener('drop', (event) => {
  if (!acceptsDrop(event)) return;
  event.preventDefault();
  dragDepth = 0;
  $('drop').hidden = true;
  const [file] = event.dataTransfer.files;
  if (file && !document.querySelector('dialog[open]')) loadSource(file);
});
$('options').addEventListener('change', renderSettings);
$('reset').addEventListener('click', () => {
  $('width').value = '640';
  $('colors').value = '256';
  document.querySelector('[name="fps"][value="15"]').checked = true;
  $('loop').checked = true;
  if (clip) { video.pause(); clip.start = 0; clip.end = Math.min(5, clip.duration); video.currentTime = 0; drawRange(); }
});

const exportDialog = $('export-dialog');
function closeExport() {
  exporting?.abort();
  exportDialog.close();
}
$('dismiss-export').addEventListener('click', closeExport);
$('cancel').addEventListener('click', closeExport);
exportDialog.addEventListener('cancel', () => exporting?.abort());
exportDialog.addEventListener('close', () => {
  $('result').removeAttribute('src');
  $('download').removeAttribute('href');
  if (resultUrl) URL.revokeObjectURL(resultUrl);
  resultUrl = '';
});
$('help').addEventListener('click', () => $('help-dialog').showModal());
document.querySelector('[data-close]').addEventListener('click', () => $('help-dialog').close());
document.querySelectorAll('dialog').forEach((dialog) => dialog.addEventListener('click', (event) => {
  if (event.target !== dialog) return;
  const r = dialog.getBoundingClientRect();
  if (event.clientX >= r.left && event.clientX <= r.right && event.clientY >= r.top && event.clientY <= r.bottom) return;
  if (dialog === exportDialog) closeExport();
  else dialog.close();
}));

$('convert').addEventListener('click', async () => {
  if (!clip || exporting || loading) return;
  video.pause();
  notice();
  const controller = new AbortController();
  exporting = controller;
  const [width, height] = outputSize(video, Number($('width').value));
  const options = { ...clip, width, height, fps: fps(), colors: Number($('colors').value), loop: $('loop').checked };
  $('export-title').textContent = 'Создание GIF';
  $('progress-view').hidden = false;
  $('result-view').hidden = true;
  $('progress-label').textContent = 'Подготовка видео…';
  $('progress').value = 0;
  exportDialog.showModal();
  try {
    const blob = await encodeGif(options, controller.signal, (done, total) => {
      $('progress').value = done / total;
      $('progress-label').textContent = 'Обработка кадров · ' + done + ' / ' + total;
    });
    controller.signal.throwIfAborted();
    resultUrl = URL.createObjectURL(blob);
    $('result').src = resultUrl;
    $('download').href = resultUrl;
    $('download').download = (clip.name.replace(/\.[^.]+$/, '') || 'animation') + '.gif';
    const size = blob.size < 1048576 ? Math.ceil(blob.size / 1024) + ' КБ' : decimal(blob.size / 1048576) + ' МБ';
    $('result-meta').textContent = width + ' × ' + height + ' · ' + decimal(interval()) + ' с · ' + size;
    $('export-title').textContent = 'GIF готов';
    $('progress-view').hidden = true;
    $('result-view').hidden = false;
    $('download').focus();
  } catch (error) {
    if (!controller.signal.aborted) { exportDialog.close(); notice(error.message || 'Не удалось создать GIF.'); }
  } finally { exporting = null; }
});

loadSource(null);
