import { GIFEncoder, quantize, applyPalette } from './vendor/gifenc.js';

const gif = GIFEncoder();
self.onmessage = ({ data }) => {
  try {
    if (data.type === 'finish') {
      gif.finish();
      const result = gif.bytesView();
      self.postMessage({ result }, [result.buffer]);
      return;
    }
    const { pixels, width, height, colors, delay, loop } = data;
    const rgba = new Uint8ClampedArray(pixels);
    const palette = quantize(rgba, colors);
    const indexed = applyPalette(rgba, palette);
    gif.writeFrame(indexed, width, height, { palette, delay, repeat: loop ? 0 : -1 });
    if (gif.bytesView().byteLength > 100 * 1024 * 1024) {
      throw new Error('GIF превысил 100 МБ. Уменьшите фрагмент, ширину или частоту кадров.');
    }
    self.postMessage({ done: true });
  } catch (error) {
    self.postMessage({ error: error.message });
  }
};
