export function releaseVideo(video) {
  video.pause();
  video.removeAttribute('src');
  video.load();
}

// Register listeners before load/seek so a cached local frame cannot race the listener.
function waitForMedia(video, eventName, perform, signal) {
  return new Promise((resolve, reject) => {
    signal?.throwIfAborted();
    const cleanup = () => {
      clearTimeout(timeout);
      video.removeEventListener(eventName, done);
      video.removeEventListener('error', failed);
      signal?.removeEventListener('abort', aborted);
    };
    const done = () => { cleanup(); resolve(); };
    const failed = () => {
      cleanup();
      reject(new Error('Не удалось прочитать видео. Попробуйте MP4 с кодеком H.264 или WebM.'));
    };
    const aborted = () => { cleanup(); reject(signal.reason); };
    const timeout = setTimeout(failed, 30000);
    video.addEventListener(eventName, done, { once: true });
    video.addEventListener('error', failed, { once: true });
    signal?.addEventListener('abort', aborted, { once: true });
    try { perform(); } catch (error) { cleanup(); reject(error); }
  });
}

export async function openVideo(url, signal) {
  const video = document.createElement('video');
  video.muted = true;
  video.playsInline = true;
  video.preload = 'auto';
  try {
    await waitForMedia(video, 'loadeddata', () => { video.src = url; }, signal);
    // MediaRecorder WebM files can omit their duration. Seeking to EOF lets
    // the browser find the last timestamp before we build the editing range.
    if (!Number.isFinite(video.duration)) {
      await waitForMedia(video, 'seeked', () => { video.currentTime = 1e10; }, signal);
      await seek(video, 0, signal);
    }
    if (!video.videoWidth || !video.videoHeight || !Number.isFinite(video.duration) || video.duration <= 0) {
      throw new Error('У файла нет видеодорожки с доступной длительностью.');
    }
    return video;
  } catch (error) {
    releaseVideo(video);
    throw error;
  }
}

export async function seek(video, time, signal) {
  signal?.throwIfAborted();
  if (!video.seeking && video.readyState >= 2 && Math.abs(video.currentTime - time) < 0.00001) return;
  await waitForMedia(video, 'seeked', () => { video.currentTime = time; }, signal);
}

export const framesFor = (seconds, fps) => Math.max(1, Math.ceil(seconds * fps - 1e-8));

export function outputSize(video, requestedWidth) {
  const scale = Math.min(requestedWidth / video.videoWidth, 1440 / video.videoHeight, 1);
  return [Math.max(1, Math.round(video.videoWidth * scale)), Math.max(1, Math.round(video.videoHeight * scale))];
}
