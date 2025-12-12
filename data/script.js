const gateway = `ws://${window.location.hostname}/ws`;
let websocket;
let mode = "web"; // default
const CHANNELS = 6;

window.addEventListener("load", onLoad);

function onLoad() {
  buildUI();
  initWebSocket();

  document.querySelectorAll("input[name='mode']").forEach(r => {
    r.addEventListener("change", evt => {
      mode = evt.target.value;
      sendMode();
      updateUI();
    });
  });

  document.getElementById("btnSave").addEventListener("click", () => {
    const angles = getCurrentSliderAngles();
    const obj = { cmd: "save", angles };
    sendJson(obj);
  });

  document.getElementById("btnClear").addEventListener("click", () => {
    sendJson({ cmd: "clear" });
  });

  document.getElementById("btnRun").addEventListener("click", () => {
    sendJson({ cmd: "run" });
  });
}

function buildUI() {
  const slidersContainer = document.getElementById("sliders-container");
  const anglesBox = document.getElementById("angles-box");
  slidersContainer.innerHTML = "";
  anglesBox.innerHTML = "";

  for (let i = 0; i < CHANNELS; i++) {
    // label box
    const box = document.createElement("div");
    box.className = "angle-box";
    box.innerHTML = `<h3>Canal ${i+1}: <span id="angleLabel${i}">90</span>°</h3>`;
    anglesBox.appendChild(box);

    // slider
    const sliderWrap = document.createElement("div");
    sliderWrap.style.width = "100%";
    const slider = document.createElement("input");
    slider.type = "range";
    slider.min = 0;
    slider.max = 180;
    slider.value = 90;
    slider.id = `slider${i}`;
    slider.dataset.index = i;
    slider.addEventListener("input", () => {
      document.getElementById(`angleLabel${i}`).innerText = slider.value;
      if (mode === "web") sendAllAngles(); // send full array on any slider move
    });
    sliderWrap.appendChild(slider);
    slidersContainer.appendChild(sliderWrap);
  }

  updateUI();
}

function initWebSocket() {
  websocket = new WebSocket(gateway);

  websocket.onopen = () => {
    console.log("WS conectado");
    sendMode(); // sincronizar modo
  };

  websocket.onclose = () => {
    console.warn("WS cerrado — reconectando en 2s");
    setTimeout(initWebSocket, 2000);
  };

  websocket.onerror = (err) => {
    console.error("WS error:", err);
  };

  websocket.onmessage = onMessage;
}

function onMessage(event) {
  let data;
  try {
    data = JSON.parse(event.data);
  } catch (e) {
    console.error("Invalid JSON from WS", e, event.data);
    return;
  }

  if (data.mode) {
    mode = data.mode;
    const radios = document.querySelectorAll("input[name='mode']");
    radios.forEach(r => { r.checked = (r.value === mode); });
    updateUI();
  }

  if (data.angles !== undefined) {
    const arr = data.angles;
    for (let i = 0; i < Math.min(arr.length, CHANNELS); i++) {
      const label = document.getElementById(`angleLabel${i}`);
      const s = document.getElementById(`slider${i}`);
      if (label) label.innerText = arr[i];
      if (s) s.value = arr[i];
    }
  }

  if (data.steps !== undefined) {
    renderSteps(data.steps);
  }
}

function sendMode() {
  const obj = { mode };
  sendJson(obj);
}

function sendAllAngles() {
  const angles = getCurrentSliderAngles();
  const obj = { angles };
  sendJson(obj);
}

function getCurrentSliderAngles() {
  const angles = [];
  for (let i = 0; i < CHANNELS; i++) {
    const el = document.getElementById(`slider${i}`);
    angles.push(parseInt(el ? el.value : 90));
  }
  return angles;
}

function sendJson(obj) {
  if (!websocket || websocket.readyState !== WebSocket.OPEN) {
    console.warn("WebSocket no abierto — mensaje no enviado:", obj);
    return;
  }
  websocket.send(JSON.stringify(obj));
}

// Render buttons Paso N
function renderSteps(stepsArray) {
  const container = document.getElementById("steps-container");
  container.innerHTML = "";
  if (!stepsArray || stepsArray.length === 0) {
    container.innerHTML = "<em>No hay pasos guardados</em>";
    return;
  }
  stepsArray.forEach((stepAngles, idx) => {
    const n = idx + 1;
    const btn = document.createElement("button");
    btn.textContent = `Paso ${n}`;
    btn.addEventListener("click", () => {
      sendJson({ cmd: "goto", step: n });
    });
    btn.title = stepAngles.join(", ");
    container.appendChild(btn);
  });
}

function updateUI() {
  for (let i = 0; i < CHANNELS; i++) {
    const slider = document.getElementById(`slider${i}`);
    if (!slider) continue;
    if (mode === "pot") {
      slider.disabled = true;
      slider.classList.add("disabled");
    } else {
      slider.disabled = false;
      slider.classList.remove("disabled");
    }
  }
}