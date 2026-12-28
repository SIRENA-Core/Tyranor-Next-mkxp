/* Tyranor MZ probe fixture: original minimal core stub.
 * NOT the proprietary RPG Maker MZ rmmz_core.js runtime.
 * The scanner/RpgMakerActivity only requires this path to exist to identify MZ;
 * the page itself is self-contained and draws an original probe screen.
 */
(function (global) {
  "use strict";
  var probe = {
    engine: "MZ",
    stub: true,
    frames: 0,
    beep: function () {
      var AudioCtx = global.AudioContext || global.webkitAudioContext;
      if (!AudioCtx) return;
      var ac = probe._audio || (probe._audio = new AudioCtx());
      var osc = ac.createOscillator();
      var gain = ac.createGain();
      osc.frequency.value = 880;
      gain.gain.value = 0.12;
      osc.connect(gain);
      gain.connect(ac.destination);
      osc.start();
      osc.stop(ac.currentTime + 0.25);
    }
  };
  global.TyranorMzProbe = probe;
}(typeof window !== "undefined" ? window : this));
