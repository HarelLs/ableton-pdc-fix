// Puts the compiled plug-in UI on the page. build.sh appends this after the WebAssembly module,
// inside one function, so createPdcUi is in scope.
const ZOOM = 1.25; // screen pixels per plug-in point, when there is room

function mount(host, { available, resized }) {
  const canvas = document.createElement('canvas');
  canvas.setAttribute('role', 'img');
  canvas.setAttribute('aria-label', 'Interactive demo of the PDCFIX control window');
  const caption = document.createElement('p');
  caption.className = 'demo-caption';
  caption.setAttribute('role', 'status');
  const NOTE = 'Live demo with example tracks: click the buttons. It does not process audio.';
  caption.textContent = NOTE;
  host.replaceChildren(canvas, caption);

  const ctx = canvas.getContext('2d');
  const still = matchMedia('(prefers-reduced-motion: reduce)').matches;
  let ui = null;
  let alive = true;
  let zoom = ZOOM;
  let frame = 0;
  let last = 0;
  let noteTimer = 0;
  let grip = null;
  let pointer = 'mouse';

  const onSelectTrack = (name) => {
    caption.textContent = `In Live, this jumps to the track “${name}”.`;
    clearTimeout(noteTimer);
    noteTimer = setTimeout(() => { caption.textContent = NOTE; }, 3000);
  };

  function draw() {
    const scale = (canvas.width / ui._pdc_width()) * ui._pdc_scale();
    ctx.setTransform(scale, 0, 0, scale, 0, 0);
    ui._pdc_paint();
  }

  // Sizes the canvas to the plug-in and tells the window how wide it now is.
  function fit(anchor, keepZoom) {
    if (!ui) return;
    const width = ui._pdc_width();
    if (!keepZoom) zoom = Math.min(ZOOM, available() / width);
    canvas.style.width = `${width * zoom}px`;
    canvas.style.height = `${ui._pdc_height() * zoom}px`;
    canvas.width = Math.round(width * zoom * devicePixelRatio);
    canvas.height = Math.round(ui._pdc_height() * zoom * devicePixelRatio);
    // A panel opened or closed: the window centres again. Dragging the corner (keepZoom) holds its left edge.
    resized(width * zoom, anchor && (keepZoom ? 'left' : 'centre'));
    draw();
  }

  // About 30 frames a second, like the plug-in.
  function tick(now) {
    frame = requestAnimationFrame(tick);
    if (now - last < 33) return;
    const seconds = (now - last) / 1000;
    last = now;
    if (ui._pdc_tick(still ? 0 : seconds)) draw();
  }

  createPdcUi({ ctx, onSelectTrack }).then((module) => {
    if (!alive) return;
    ui = module;
    ui._pdc_create();
    ui._pdc_tick(0.2); // enough audio to fill the analyzer
    ui._pdc_tick(0);
    // On a phone the whole window would be too small to read: start with both side panels closed.
    if (available() < ui._pdc_width() * 0.7) {
      for (const x of [154, 94]) { // DIFF, then CHANNELS
        ui._pdc_mouse_down(x, 14);
        ui._pdc_mouse_up(x, 14);
        ui._pdc_take_resize();
      }
      ui._pdc_mouse_leave();
      ui._pdc_tick(0);
    }
    fit(false);
    last = performance.now();
    frame = requestAnimationFrame(tick);
    document.fonts?.load('500 8px PDCMono').then(() => alive && draw());
  });

  // The page's pointer, in the plug-in window's own units.
  const at = (e) => {
    const box = canvas.getBoundingClientRect();
    return [(e.clientX - box.left) / zoom, (e.clientY - box.top) / zoom];
  };

  function after() {
    if (ui._pdc_take_resize()) fit(true);
    ui._pdc_tick(0);
    draw();
  }

  canvas.addEventListener('pointerdown', (e) => {
    pointer = e.pointerType;
    if (!ui || pointer !== 'mouse' || e.button !== 0) return;
    const [x, y] = at(e);
    canvas.setPointerCapture(e.pointerId);
    // The corner is the host's resize handle (Live's, in the real plug-in).
    if (x > ui._pdc_width() - 12 && y > ui._pdc_height() - 12) {
      grip = { x: e.clientX, y: e.clientY, w: ui._pdc_width(), h: ui._pdc_height(), maxW: available() / zoom };
      return;
    }
    ui._pdc_mouse_down(x, y);
    after();
  });

  // Touch acts on tap, so that scrolling the window over the demo does not press buttons.
  canvas.addEventListener('click', (e) => {
    if (!ui || pointer === 'mouse') return;
    ui._pdc_mouse_down(...at(e));
    ui._pdc_mouse_up(...at(e));
    after();
  });

  canvas.addEventListener('pointermove', (e) => {
    if (!ui || e.pointerType !== 'mouse') return;
    if (grip) {
      const w = Math.min(grip.w + (e.clientX - grip.x) / zoom, grip.maxW);
      ui._pdc_set_size(Math.round(w), Math.round(grip.h + (e.clientY - grip.y) / zoom));
      fit(true, true);
      return;
    }
    const [x, y] = at(e);
    canvas.style.cursor = x > ui._pdc_width() - 12 && y > ui._pdc_height() - 12 ? 'nwse-resize' : 'default';
    ui._pdc_mouse_move(x, y);
    after();
  });

  canvas.addEventListener('pointerup', (e) => {
    if (!ui || pointer !== 'mouse') return;
    if (!grip) ui._pdc_mouse_up(...at(e));
    grip = null;
    after();
  });

  canvas.addEventListener('pointerleave', () => {
    if (!ui || grip) return;
    ui._pdc_mouse_leave();
    after();
  });

  canvas.addEventListener('wheel', (e) => {
    if (!ui) return;
    // Only swallow the scroll if the track list used it.
    if (ui._pdc_mouse_wheel(-e.deltaY / (e.deltaMode ? 1 : 30))) {
      e.preventDefault();
      after();
    }
  }, { passive: false });

  return {
    refit: () => fit(false),
    destroy() {
      alive = false;
      clearTimeout(noteTimer);
      cancelAnimationFrame(frame);
      ui?._pdc_destroy();
      ui = null;
    },
  };
}

window.PREVIEWS = { ...window.PREVIEWS, pdcfix: mount };
