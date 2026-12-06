export function boot(commit) {
  const canvas = document.getElementById('canvas');
  const launch = document.getElementById('launch');
  const status = document.getElementById('status');
  const play = document.getElementById('play');
  const params = new URLSearchParams(location.search);
  let touchLaunch = false;
  let ready = false;
  let wantedLock = false;
  let hadLock = false;
  let failed = false;

  function reportError(message) {
    failed = true;
    launch.hidden = false;
    status.textContent = message;
    play.disabled = false;
    play.textContent = 'Retry';
  }

  function resize() {
    if (ready && !failed) {
      application._hc_resize(Math.round(canvas.clientWidth), Math.round(canvas.clientHeight));
    }
  }

  const observer = new ResizeObserver(resize);
  observer.observe(canvas);
  const application = {
    canvas,
    locateFile: (file) => new URL(file, import.meta.url).href,
    onCapture: (wanted) => { wantedLock = wanted; },
    onGameReady: () => {
      ready = true;
      resize();
      document.documentElement.dataset.build = commit;
      status.textContent = 'Keyboard and mouse or touchscreen';
      play.disabled = false;
    },
    onGameError: reportError,
    onAbort: () => reportError('The WebAssembly game could not start. Reload to try again.'),
  };
  if (params.get('test') === '1') {
    application.onGameFrame = (state) => { window.hyperbolicraftState = state; };
  }
  window.Module = application;

  play.addEventListener('pointerdown', (event) => { touchLaunch = event.pointerType === 'touch'; });
  play.addEventListener('click', (event) => {
    if (failed) { location.reload(); return; }
    if (!ready) return;
    launch.hidden = true;
    canvas.focus({ preventScroll: true });
    const touch = event.detail !== 0 && touchLaunch;
    application._hc_begin(Number(touch));
    if (touch && touchLaunch && document.documentElement.requestFullscreen) {
      document.documentElement.requestFullscreen({ navigationUI: 'hide' }).catch(() => {});
    }
  });

  canvas.addEventListener('pointerdown', (event) => {
    if (!ready || failed || !launch.hidden) return;
    canvas.focus({ preventScroll: true });
    if (application._hc_pointer(Number(event.pointerType === 'touch'))) event.preventDefault();
  });
  canvas.addEventListener('contextmenu', (event) => event.preventDefault());
  canvas.addEventListener('touchcancel', () => {
    if (ready && !failed) application._hc_cancel_touch();
  });
  document.addEventListener('pointerlockchange', () => {
    const hasLock = document.pointerLockElement === canvas;
    if (ready && !failed && hadLock && !hasLock && wantedLock) application._hc_lost_focus();
    hadLock = hasLock;
  });
  window.addEventListener('blur', () => {
    if (ready && !failed) application._hc_lost_focus();
  });
  document.addEventListener('visibilitychange', () => {
    if (document.hidden && ready && !failed) application._hc_lost_focus();
  });
  canvas.addEventListener('webglcontextlost', (event) => {
    event.preventDefault();
    if (ready) application._hc_stop();
    reportError('The graphics context was lost. Reload to restart the world.');
  });

  const runtime = document.createElement('script');
  runtime.src = new URL('hyperbolicraft.js', import.meta.url).href;
  runtime.onerror = () => reportError('The game files could not be downloaded. Reload to try again.');
  document.head.append(runtime);
}
