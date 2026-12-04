import { framesFor, openVideo, releaseVideo, seek } from './media.js';

function workerRequest(worker, message, transfer, signal) {
  return new Promise((resolve, reject) => {
    signal.throwIfAborted();
    const cleanup = () => {
      worker.onmessage = null;
      worker.onerror = null;
      signal.removeEventListener('abort', abort);
    };
    const abort = () => { cleanup(); reject(signal.reason); };
    worker.onmessage = ({ data }) => {
      cleanup();
      if (data.error) reject(new Error(data.error));
      else resolve(data);
    };
    worker.onerror = () => { cleanup(); reject(new Error('Ошибка кодировщика GIF. Откройте приложение через локальный веб-сервер и повторите попытку.')); };
    signal.addEventListener('abort', abort, { once: true });
    try { worker.postMessage(message, transfer); } catch (error) { cleanup(); reject(error); }
  });
}

export async function encodeGif(options, signal, onProgress) {
  const { url, width, height, start, end, fps, colors, loop } = options;
  const source = await openVideo(url, signal);
  let worker;
  try {
    worker = new Worker(new URL('./encoder-worker.js', import.meta.url), { type: 'module' });
    const canvas = document.createElement('canvas');
    canvas.width = width;
    canvas.height = height;
    const ctx = canvas.getContext('2d', { willReadFrequently: true, alpha: false });
    const duration = end - start;
    const frames = framesFor(duration, fps);
    const totalTicks = Math.max(frames, Math.round(duration * 100));
    // GIF stores delays in centiseconds. Rounded boundaries avoid cumulative
    // timing drift for rates such as 15 and 24 FPS.
    let previousTick = 0;
    for (let index = 0; index < frames; index++) {
      await seek(source, start + index / fps, signal);
      ctx.drawImage(source, 0, 0, width, height);
      const pixels = ctx.getImageData(0, 0, width, height).data.buffer;
      const nextTick = Math.max(previousTick + 1, Math.min(totalTicks - (frames - index - 1), Math.round((index + 1) * 100 / fps)));
      await workerRequest(worker, { pixels, width, height, colors, loop, delay: 10 * (nextTick - previousTick) }, [pixels], signal);
      previousTick = nextTick;
      onProgress(index + 1, frames);
    }
    const { result } = await workerRequest(worker, { type: 'finish' }, [], signal);
    return new Blob([result], { type: 'image/gif' });
  } finally {
    worker?.terminate();
    releaseVideo(source);
  }
}
