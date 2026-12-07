// 추천 받기 / 알고리즘 보기 두 페이지의 state와 render를 맡는 스크립트
// 계산은 하지 않고 worker(worker.js)에서 도는 main.c wasm 엔진의 web_* 함수를 호출함
// 추천 받기 입력은 localStorage에 저장, 알고리즘 보기는 마지막 추천 결과나 시연 시나리오를 보여 줌
"use strict";

const DATA_FILES = ["ai.csv", "types.csv", "profiles.csv", "tasks.csv"];
const REASONS = ["마감 지남", "가능한 AI 없음", "소모량 알 수 없음", "한도 부족"];
// 엔진의 미배분 이유 → 추천 받기에 보일 쉬운 문구
const EASY_REASON = {
  "한도 부족": "남은 사용량이 모자람",
  "소모량 알 수 없음": "이 AI로 얼마나 드는지 측정 데이터 없음",
  "가능한 AI 없음": "이 유형을 맡길 AI 없음",
  "마감 지남": "이미 마감 지남"
};
// ai.csv 주기 표기 → 화면 표기
const WINDOW_TEXT = { "4h": "4시간마다", "5h": "5시간마다", "1d": "매일", "1w": "매주", "1mo": "매달" };
// 시연 시나리오 기준 시각 (main.c DEFAULT_NOW와 같음)
const DEMO_NOW = "2026-12-01 14:00";
const MAX_UNITS = 20;
const NAME_BYTES = 95;
const SUBJECT_BYTES = 47;
// 엔진이 받는 과제 최대 개수 (main.c MAX_TASK)
const MAX_TASKS = 50;
// 추천 받기 입력을 저장하는 localStorage key
const STORE_KEY = "quotaLab.rec.v1";
const MISSING_TEXT = "남은 양을 넣거나 '이 AI 안 씀'을 체크하세요";
const VERIFY_CARDS = { random: "verify-metrics-card", tie: "tie-card", counter: "counter-card", dp: "dp-card", time: "time-card", all: "verify-metrics-card" };
const VERIFY_NAMES = { random: "무작위 비교", tie: "동률 고정 테스트", counter: "반례", dp: "DP 비교", time: "실행 시간 측정" };
const SCENARIO_NAMES = { demo: "시연 시나리오 (데모 값)", max: "최대치 비교 (전부 최대치)", rec: "추천 받기 입력" };
const reduceMotion = window.matchMedia("(prefers-reduced-motion: reduce)");

// web_load로 받은 고정 데이터와 원본 CSV
const data = { ai: [], types: [], profiles: [], exampleTasks: [], csv: null };
// 페이지별 마지막 스크롤 위치
const pageScroll = { "page-rec": 0, "page-algo": 0 };
// 엔진에 지금 읽혀 있는 '안 씀' AI 목록 (빈 문자열 = 원본 ai.csv)
let loadedOff = "";
// 추천 받기 state: 입력, 마지막 결과와 그 입력, 결과 뒤에 입력이 바뀌었는지(stale)
const rec = {
  runId: 0,
  quota: new Map(),
  tasks: [],
  form: { type: null, value: 3 },
  last: null,
  lastInput: null,
  stale: false
};
// 알고리즘 보기 state: 보고 있는 입력과 결과, 시나리오 비교, 처음 열었는지
const algo = { input: null, last: null, compare: {}, recRun: 0, opened: false };
let ready = false;
let busy = 0;

const pending = new Map();
let callSeq = 0;
// main.c wasm 엔진을 도는 worker, file://에서는 생성이 막혀 null로 둠
let worker = null;
try {
  worker = new Worker("./worker.js");
} catch (err) {
  worker = null;
}

// worker 응답을 id로 찾아 호출한 쪽 Promise에 돌려줌
if (worker) {
  worker.addEventListener("message", (event) => {
    const job = pending.get(event.data.id);
    if (!job) return;
    pending.delete(event.data.id);
    if (event.data.error) job.reject(new Error(event.data.error));
    else job.resolve(event.data.result);
  });

  worker.addEventListener("error", () => {
    setStatus("WebAssembly 엔진을 불러오지 못했습니다. engine.js와 engine.wasm이 ui 폴더에 있는지, 로컬 서버로 열었는지 확인하세요.");
  });
}

// 엔진의 web_* 함수 호출: 함수 이름과 문자열 인자를 worker로 보내고 JSON 결과를 Promise로 받음
function engineCall(name, ...args) {
  return new Promise((resolve, reject) => {
    // worker가 없으면(file://) 바로 실패
    if (!worker) {
      reject(new Error("엔진을 시작하지 못했습니다"));
      return;
    }
    const id = ++callSeq;
    pending.set(id, { resolve, reject });
    worker.postMessage({ id, name, args });
  });
}

// CSV 문자열 → header와 record 배열 (따옴표 안 쉼표·줄바꿈 처리)
function parseCSV(text) {
  if (text.charCodeAt(0) === 0xfeff) text = text.slice(1);
  const rows = [];
  let row = [];
  let field = "";
  let quoted = false;
  let started = false;
  for (let i = 0; i < text.length; i++) {
    const c = text[i];
    if (quoted) {
      if (c === '"') {
        if (text[i + 1] === '"') {
          field += '"';
          i++;
        } else {
          quoted = false;
        }
      } else {
        field += c;
      }
      continue;
    }
    // 칸 시작의 따옴표만 quoted 시작으로 봄
    if (c === '"' && field.trim() === "") {
      quoted = true;
      field = "";
      started = true;
    } else if (c === ",") {
      row.push(field);
      field = "";
      started = true;
    } else if (c === "\r" || c === "\n") {
      if (c === "\r" && text[i + 1] === "\n") i++;
      row.push(field);
      rows.push(row);
      row = [];
      field = "";
      started = false;
    } else {
      field += c;
      started = true;
    }
  }
  if (started || field !== "" || row.length) {
    row.push(field);
    rows.push(row);
  }
  const lines = rows.filter((r) => r.some((v) => v.trim() !== ""));
  if (!lines.length) return { header: [], records: [] };
  const header = lines[0].map((h) => h.trim());
  const records = lines.slice(1).map((r) => {
    const record = {};
    header.forEach((h, k) => { record[h] = (r[k] === undefined ? "" : r[k]).trim(); });
    return record;
  });
  return { header, records };
}

// DOM 요소 하나 만들기
function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

// 카드 안의 표·지표·빈 상태 요소 묶음
function cardParts(card) {
  return {
    table: card.querySelector(".table-scroll"),
    tbody: card.querySelector("tbody"),
    metrics: card.querySelector(".metrics"),
    empty: card.querySelector(".empty"),
    message: card.querySelector(".empty p")
  };
}

// 표를 숨기고 빈 상태 문구 표시
function showEmpty(parts, message) {
  if (parts.table) parts.table.hidden = true;
  parts.empty.hidden = false;
  parts.message.textContent = message;
}

// 행을 다시 render하고 표 표시
function fillTable(parts, rows, buildRow) {
  parts.tbody.replaceChildren(...rows.map(buildRow));
  parts.table.hidden = false;
  parts.empty.hidden = true;
}

// 칸 배열로 tr 하나, flagged면 주황 배경 (마감 임박 행에만 씀)
function row(cells, flagged) {
  const tr = el("tr", flagged ? "is-flagged" : "");
  for (const cell of cells) {
    const td = el("td");
    if (cell instanceof Node) td.append(cell);
    else td.textContent = cell;
    tr.append(td);
  }
  return tr;
}

// [이름, 값, 경고] 목록으로 지표 칸 render
function fillMetrics(dl, items) {
  dl.replaceChildren(...items.map(([label, value, alert]) => {
    const div = el("div");
    const dd = el("dd", alert ? "is-alert" : "");
    if (value instanceof Node) dd.append(value);
    else dd.textContent = value;
    div.append(el("dt", "", label), dd);
    return div;
  }));
  dl.hidden = false;
}

// 머리글과 행으로 표 하나 새로 만들기
function simpleTable(label, headers, rows) {
  const wrap = el("div", "table-scroll");
  wrap.setAttribute("role", "region");
  wrap.setAttribute("aria-label", label);
  wrap.tabIndex = 0;
  const table = el("table");
  table.setAttribute("aria-label", label);
  const head = el("tr");
  for (const h of headers) {
    const th = el("th", "", h);
    th.scope = "col";
    head.append(th);
  }
  const thead = el("thead");
  thead.append(head);
  const tbody = el("tbody");
  tbody.append(...rows);
  table.append(thead, tbody);
  wrap.append(table);
  return wrap;
}

// 마감 임박 배지 또는 "아니오"
function urgentFlag(urgent) {
  return urgent ? el("span", "flag", "마감 임박") : el("span", "flag-quiet", "아니오");
}

// 100% 미만 달성률만 빨간 글자
function rateCell(text) {
  const value = parseFloat(text);
  if (Number.isFinite(value) && value < 100) return el("span", "rate-low", text);
  return document.createTextNode(text);
}

// 두 자리 0 채우기
function pad(n) {
  return String(n).padStart(2, "0");
}

// Date → datetime-local 입력값 (YYYY-MM-DDTHH:MM)
function inputTime(date) {
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}T${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

// datetime-local 값 → 엔진 시각 형식 (YYYY-MM-DD HH:MM), 형식이 다르면 null
function engineTime(value) {
  return /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}$/.test(value) ? value.replace("T", " ") : null;
}

// 엔진 시각 문자열 → Date
function engineDate(text) {
  return new Date(text.replace(" ", "T"));
}

// UTF-8 바이트 수 (엔진의 과제명·과목 길이 제한이 바이트 기준)
function byteLength(text) {
  return new TextEncoder().encode(text).length;
}

// 사이드바 엔진 상태 문구
function setStatus(text) {
  document.getElementById("engine-status").textContent = text;
}

// 칸 아래 오류 문구와 aria-invalid 표시
function setFieldError(control, errorEl, message) {
  control.setAttribute("aria-invalid", message ? "true" : "false");
  errorEl.textContent = message || "";
}

// 주기 표기 → "5시간마다" 같은 화면 문구, 모르는 형식은 그대로
function windowText(w) {
  if (WINDOW_TEXT[w]) return WINDOW_TEXT[w];
  const m = /^(\d+)(h|d|w|mo)$/.exec(w || "");
  if (!m) return w;
  return `${m[1]}${{ h: "시간", d: "일", w: "주", mo: "달" }[m[2]]}마다`;
}

// 주기 표기 → "5시간" 같은 재설정 안내 문구
function periodText(w) {
  const m = /^(\d+)(h|d|w|mo)$/.exec(w || "");
  return m ? `${m[1]}${{ h: "시간", d: "일", w: "주", mo: "달" }[m[2]]}` : w;
}

// ai_id → web_load가 준 AI 정보
function aiById(id) {
  return data.ai.find((a) => a.id === id);
}

// 서비스+플랜 이름 (추천 받기용)
function aiName(id) {
  const ai = aiById(id);
  return ai ? `${ai.service} ${ai.plan}`.trim() : id;
}

// 이름 + (ai_id) (알고리즘 보기용)
function aiLabel(id) {
  return `${aiName(id)} (${id})`;
}

// "짧은 한도 (5시간마다)" 형식, s = 세션(짧은), l = 주간(긴)
function sideName(ai, side) {
  return `${side === "s" ? "짧은 한도" : "긴 한도"} (${windowText(side === "s" ? ai.sWindow : ai.lWindow)})`;
}

// 유형 코드 → 이름·1단위 기준
function typeInfo(code) {
  return data.types.find((t) => t.code === code) || { code, name: code, unit: "" };
}

// 한도가 있는 쪽만 (한도 -1 = 없음)
function sides(ai) {
  return ["s", "l"].filter((side) => (side === "s" ? ai.sLimit : ai.lLimit) >= 0);
}

// 한쪽 한도값
function limitOf(ai, side) {
  return side === "s" ? ai.sLimit : ai.lLimit;
}

// 엔진 실행 중이면 data-engine 버튼을 모두 잠금
function setBusy(delta) {
  busy += delta;
  for (const button of document.querySelectorAll("[data-engine]")) {
    // 기본 모드 AI 버튼은 알고리즘 보기 결과가 있어야 누를 수 있음
    const needsRun = button.dataset.basic && button.dataset.basic !== "example" && !algo.last;
    button.disabled = busy > 0 || !ready || !!needsRun;
  }
  // 추천 받기를 한 번 해야 "추천 받기 입력으로 돌아가기" 가능
  document.getElementById("scenario-rec").disabled = busy > 0 || !ready || !rec.lastInput;
}

const recBase = document.getElementById("rec-base");
const recBaseError = document.getElementById("rec-base-error");

// 추천 받기 기준 시각 (엔진 형식)
function recBaseTime() {
  return engineTime(recBase.value);
}

// 기준 시각 빈칸 검사
function checkRecBase() {
  const ok = !!recBaseTime();
  setFieldError(recBase, recBaseError, ok ? "" : "기준 시각을 날짜와 시각까지 입력하세요.");
  return ok;
}

// 추천 받기 입력(기준 시각, 남은 양, 안 씀, 과제)을 localStorage에 저장, 저장 실패는 무시
function saveRec() {
  try {
    const quota = {};
    for (const [id, q] of rec.quota) quota[id] = { s: q.s, l: q.l, sr: q.sr, lr: q.lr, off: q.off };
    localStorage.setItem(STORE_KEY, JSON.stringify({ base: recBase.value, quota, tasks: rec.tasks }));
  } catch (err) {
    return;
  }
}

// localStorage에서 추천 받기 입력 복원, 깨진 값과 모르는 AI·유형은 버림
function loadRec() {
  let saved = null;
  try {
    saved = JSON.parse(localStorage.getItem(STORE_KEY) || "null");
  } catch (err) {
    saved = null;
  }
  if (!saved || typeof saved !== "object") return;
  // 형식이 맞는 기준 시각만 복원
  if (typeof saved.base === "string" && engineTime(saved.base)) recBase.value = saved.base;
  if (saved.quota && typeof saved.quota === "object") {
    for (const ai of data.ai) {
      const q = saved.quota[ai.id];
      if (!q) continue;
      rec.quota.set(ai.id, { s: String(q.s ?? ""), l: String(q.l ?? ""), sr: String(q.sr ?? ""), lr: String(q.lr ?? ""), off: !!q.off });
    }
  }
  // 지금 유형 목록에 있는 과제만, 최대 50개
  if (Array.isArray(saved.tasks)) {
    rec.tasks = saved.tasks
      .filter((t) => t && typeof t.id === "string" && typeof t.name === "string" && data.types.some((x) => x.code === t.type))
      .slice(0, MAX_TASKS)
      .map((t) => ({ id: t.id, name: t.name, subject: String(t.subject || ""), type: t.type, units: Number(t.units), value: Number(t.value), deadline: String(t.deadline || "") }));
  }
}

// 입력 초기화: 확인 후 localStorage와 화면의 입력·결과를 모두 비움
function resetInputs() {
  if (!window.confirm("입력한 남은 양, '이 AI 안 씀' 체크, 과제, 기준 시각을 모두 지울까요?")) return;
  try {
    localStorage.removeItem(STORE_KEY);
  } catch (err) {
    setStatus("브라우저 저장소를 지우지 못했습니다");
  }
  for (const ai of data.ai) rec.quota.set(ai.id, { s: "", l: "", sr: "", lr: "", off: false });
  rec.tasks = [];
  rec.last = null;
  rec.lastInput = null;
  rec.stale = false;
  // 알고리즘 보기가 지운 추천 결과를 보고 있었으면 다음에 시연 시나리오로
  if (algo.input && algo.input.label === "rec") {
    algo.input = null;
    algo.last = null;
  }
  recBase.value = inputTime(new Date());
  checkRecBase();
  setDeadlineDefault(true);
  renderRecAi();
  renderRecTasks();
  document.getElementById("rec-results").hidden = true;
  document.getElementById("rec-stale").hidden = true;
  document.getElementById("tasks-note").textContent = "입력을 초기화했습니다.";
  setRecMessage("");
  setBusy(0);
}

// 입력이 바뀔 때마다 호출: localStorage 저장, 결과가 있으면 흐리게(stale)
function markRecStale() {
  saveRec();
  if (rec.last && !rec.stale) {
    rec.stale = true;
    document.getElementById("rec-stale").hidden = false;
    document.getElementById("rec-results").classList.add("is-stale");
    renderAlgoHeader();
  }
}

// 남은 양 범위 검사: 0~한도, 회(B형)는 정수
function checkLeft(ai, side, value) {
  const limit = limitOf(ai, side);
  // 빈칸은 여기서 통과, checkRecQuota가 카드 단위로 따로 잡음
  if (String(value).trim() === "") return "";
  const v = Number(value);
  if (!Number.isFinite(v)) return "숫자를 입력하세요.";
  if (v < 0 || v > limit) return `0~${limit} 사이로 입력하세요.`;
  if (ai.measure === "B" && !Number.isInteger(v)) return "정수로 입력하세요.";
  return "";
}

// 재설정 시각 검사: 비우면 자동(기준 시각 + 주기), 기준 시각보다 뒤
function checkReset(value) {
  if (!value) return "";
  const t = engineTime(value);
  if (!t) return "날짜와 시각까지 입력하세요.";
  const base = recBaseTime();
  if (base && t <= base) return "기준 시각보다 뒤여야 합니다.";
  return "";
}

// 빈칸인 한도 쪽, 안 씀이면 없음
function missingSides(ai) {
  const q = rec.quota.get(ai.id);
  if (q.off) return [];
  return sides(ai).filter((side) => String(q[side]).trim() === "");
}

// 빈칸 카드 강조와 안내 문구
function setCardMissing(ai, on) {
  const card = document.querySelector(`.rec-ai[data-ai="${ai.id}"]`);
  card.classList.toggle("is-missing", on);
  card.querySelector(".rec-ai-msg").textContent = on ? MISSING_TEXT : "";
}

// 빈칸을 다 채우면 강조 해제
function refreshMissing(ai) {
  const card = document.querySelector(`.rec-ai[data-ai="${ai.id}"]`);
  if (card.classList.contains("is-missing") && !missingSides(ai).length) setCardMissing(ai, false);
}

// 1단계 AI 카드 하나 render: 남은 양 칸, 자세히(재설정 시각), 이 AI 안 씀 체크
function buildRecAiCard(ai) {
  const q = rec.quota.get(ai.id);
  const card = el("article", "rec-ai");
  card.dataset.ai = ai.id;
  const head = el("header", "rec-ai-head");
  const title = el("h4", "", aiName(ai.id));
  const offLabel = el("label", "skip-toggle");
  const off = el("input");
  off.type = "checkbox";
  off.id = `r-${ai.id}-off`;
  offLabel.append(off, document.createTextNode(" 이 AI 안 씀"));
  head.append(title, offLabel);
  card.append(head);

  const inputs = [];
  for (const side of sides(ai)) {
    const limit = limitOf(ai, side);
    const field = el("div", "field rec-side");
    const label = el("label", "", sideName(ai, side));
    label.htmlFor = `r-${ai.id}-${side}`;
    const line = el("div", "quota-input-row");
    const input = el("input");
    input.type = "number";
    input.id = `r-${ai.id}-${side}`;
    input.min = "0";
    input.max = String(limit);
    input.step = ai.measure === "B" ? "1" : "any";
    input.inputMode = "decimal";
    // 예시 값: 한도 100이면 70, 아니면 한도의 70%
    input.placeholder = `예: ${limit === 100 ? 70 : Math.round(limit * 0.7)}`;
    input.value = q[side];
    const error = el("span", "field-error");
    error.id = `${input.id}-error`;
    error.setAttribute("aria-live", "polite");
    input.setAttribute("aria-describedby", error.id);
    line.append(el("span", "quota-prefix", "남은 양"), input, el("span", "quota-suffix", `/ ${limit} ${ai.unit}`));
    field.append(label, line, error);
    input.addEventListener("input", () => {
      q[side] = input.value;
      setFieldError(input, error, checkLeft(ai, side, input.value));
      refreshMissing(ai);
      markRecStale();
    });
    inputs.push(input);
    card.append(field);
  }

  const more = el("details", "rec-more");
  const summary = el("summary", "", "자세히");
  more.append(summary);
  const info = el("p", "rec-more-info", `${ai.model !== "-" ? `${ai.model} · ` : ""}${ai.note}`);
  more.append(info);
  for (const side of sides(ai)) {
    const field = el("div", "field");
    const label = el("label", "", `${side === "s" ? "짧은 한도" : "긴 한도"} 재설정 시각 (비우면 기준 시각 + ${periodText(side === "s" ? ai.sWindow : ai.lWindow)})`);
    const input = el("input");
    input.type = "datetime-local";
    input.id = `r-${ai.id}-${side}r`;
    label.htmlFor = input.id;
    input.value = q[`${side}r`];
    const error = el("span", "field-error");
    error.id = `${input.id}-error`;
    error.setAttribute("aria-live", "polite");
    input.setAttribute("aria-describedby", error.id);
    input.addEventListener("input", () => {
      q[`${side}r`] = input.value;
      setFieldError(input, error, checkReset(input.value));
      markRecStale();
    });
    field.append(label, input, error);
    more.append(field);
    inputs.push(input);
  }
  card.append(more);
  card.append(el("p", "rec-ai-msg"));

  off.checked = q.off;
  // 안 씀이면 카드를 흐리게 하고 칸을 잠금
  const applyOff = () => {
    card.classList.toggle("is-off", q.off);
    for (const input of inputs) input.disabled = q.off;
  };
  off.addEventListener("change", () => {
    q.off = off.checked;
    applyOff();
    refreshMissing(ai);
    markRecStale();
  });
  applyOff();
  return card;
}

// AI 카드 전체 다시 render
function renderRecAi() {
  const box = document.getElementById("rec-ai-list");
  box.replaceChildren(...data.ai.map(buildRecAiCard));
  box.classList.toggle("hide-off", document.getElementById("hide-unused-ai").checked);
}

// 예시 남은 양: main.c DEMO_QUOTA 값(web_load의 demoS/demoL)으로 채우고 재설정·안 씀은 비움
function fillDemo() {
  if (!window.confirm("main.c의 예시 남은 양(DEMO_QUOTA)으로 채울까요? 지금 넣은 값, 재설정 시각, '이 AI 안 씀' 체크가 바뀝니다.")) return;
  for (const ai of data.ai) {
    const q = rec.quota.get(ai.id);
    q.off = false;
    q.sr = "";
    q.lr = "";
    for (const side of sides(ai)) q[side] = String(side === "s" ? ai.demoS : ai.demoL);
  }
  renderRecAi();
  markRecStale();
}

// 모든 한도를 최대치로 채움
function fillMax() {
  if (!window.confirm("모든 AI의 남은 양을 한도까지 가득 찬 상태로 채울까요? 지금 넣은 값과 '이 AI 안 씀' 체크가 바뀝니다.")) return;
  for (const ai of data.ai) {
    const q = rec.quota.get(ai.id);
    q.off = false;
    for (const side of sides(ai)) q[side] = String(limitOf(ai, side));
  }
  renderRecAi();
  markRecStale();
}

// 비어 있는 가장 작은 T번호
function nextTaskId() {
  for (let k = 1; k < 1000; k++) {
    const id = `T${pad(k)}`;
    if (!rec.tasks.some((t) => t.id === id)) return id;
  }
  return `T${Date.now()}`;
}

// 2단계 과제 목록 render, 삭제는 확인 후
function renderRecTasks() {
  const body = document.getElementById("rec-task-body");
  const table = body.closest(".table-scroll");
  const empty = document.getElementById("rec-task-empty");
  if (!rec.tasks.length) {
    table.hidden = true;
    empty.hidden = false;
    return;
  }
  body.replaceChildren(...rec.tasks.map((t) => {
    const remove = el("button", "choice-button row-button", "삭제");
    remove.type = "button";
    remove.setAttribute("aria-label", `${t.name} 삭제`);
    remove.addEventListener("click", () => {
      if (!window.confirm(`'${t.name}'을(를) 삭제할까요?`)) return;
      rec.tasks = rec.tasks.filter((x) => x !== t);
      document.getElementById("tasks-note").textContent = `'${t.name}'을(를) 삭제했습니다.`;
      renderRecTasks();
      markRecStale();
    });
    const type = typeInfo(t.type);
    return row([t.name, t.subject, `${type.name} (1단위 = ${type.unit})`, String(t.units), String(t.value), t.deadline, remove]);
  }));
  table.hidden = false;
  empty.hidden = true;
}

// tasks.csv 예시 과제 그대로 (시연 시나리오용, 원래 마감)
function exampleTasksAsIs() {
  return data.exampleTasks.map((r) => ({
    id: r.task_id,
    name: r.name,
    subject: r.subject,
    type: r.type_code,
    units: r.units,
    value: r.value,
    deadline: r.deadline
  }));
}

// 예시 과제의 마감을 기준 시각 기준으로 다시 계산
// 가장 이른 마감 = 기준 시각 + 1일, 나머지는 tasks.csv의 마감 간격 유지
function exampleTasksFrom(base) {
  const tasks = exampleTasksAsIs();
  const first = Math.min(...tasks.map((t) => engineDate(t.deadline).getTime()));
  const start = engineDate(base);
  start.setDate(start.getDate() + 1);
  return tasks.map((t) => {
    const due = new Date(start.getTime() + (engineDate(t.deadline).getTime() - first));
    return { ...t, units: Number(t.units), value: Number(t.value), deadline: engineTime(inputTime(due)) };
  });
}

// 예시 과제 넣기, 기존 과제가 있으면 확인 후 교체
function loadExample() {
  if (!checkRecBase()) {
    recBase.focus();
    return;
  }
  if (rec.tasks.length && !window.confirm(`지금 과제 ${rec.tasks.length}개를 지우고 예시 과제로 바꿀까요?`)) return;
  // 과제 50개 제한
  if (data.exampleTasks.length > MAX_TASKS) {
    document.getElementById("tasks-note").textContent = `과제는 최대 ${MAX_TASKS}개입니다.`;
    return;
  }
  rec.tasks = exampleTasksFrom(recBaseTime());
  document.getElementById("tasks-note").textContent = `예시 과제 ${rec.tasks.length}개를 넣었습니다. 마감은 기준 시각 + 1~4일입니다.`;
  renderRecTasks();
  markRecStale();
}

// 선택한 유형의 1단위 기준 표시
function setUnitHint() {
  const hint = document.getElementById("task-units-hint");
  hint.textContent = rec.form.type ? `1단위 = ${typeInfo(rec.form.type).unit}` : "유형을 고르면 1단위 기준이 보입니다";
}

// 유형 버튼 (기본 선택 없음)
function renderTypeChoices() {
  const box = document.getElementById("task-type");
  box.replaceChildren(...data.types.map((t) => {
    const button = el("button", "choice-button type-choice");
    button.type = "button";
    button.dataset.type = t.code;
    button.setAttribute("aria-pressed", "false");
    button.append(el("strong", "", t.name), el("small", "", t.unit));
    button.addEventListener("click", () => {
      rec.form.type = t.code;
      for (const b of box.querySelectorAll("button")) b.setAttribute("aria-pressed", String(b === button));
      setUnitHint();
      setFieldError(box, document.getElementById("task-type-error"), "");
    });
    return button;
  }));
}

// 중요도 버튼 1~5 (기본 3)
function renderValueChoices() {
  const box = document.getElementById("task-value");
  box.replaceChildren(...[1, 2, 3, 4, 5].map((v) => {
    const button = el("button", "choice-button value-choice", String(v));
    button.type = "button";
    button.setAttribute("aria-pressed", String(v === rec.form.value));
    button.addEventListener("click", () => {
      rec.form.value = v;
      for (const b of box.querySelectorAll("button")) b.setAttribute("aria-pressed", String(b === button));
      setFieldError(box, document.getElementById("task-value-error"), "");
    });
    return button;
  }));
}

// 마감 기본값 = 기준 시각 + 1일, 직접 고친 뒤에는 그대로
function setDeadlineDefault(force) {
  const deadline = document.getElementById("task-deadline");
  if (force) delete deadline.dataset.touched;
  if (recBaseTime() && !deadline.dataset.touched) {
    const next = new Date(recBase.value);
    next.setDate(next.getDate() + 1);
    deadline.value = inputTime(next);
  }
}

// 과제 추가: 칸마다 검사, 통과하면 목록에 넣고 유형·중요도·마감은 유지
function submitTask(event) {
  event.preventDefault();
  const nameInput = document.getElementById("task-name");
  const subjectInput = document.getElementById("task-subject");
  const unitsInput = document.getElementById("task-units");
  const deadlineInput = document.getElementById("task-deadline");
  const name = nameInput.value.trim();
  const subject = subjectInput.value.trim();
  const units = Number(unitsInput.value);
  const deadline = engineTime(deadlineInput.value);
  const base = recBaseTime();
  // [칸, 오류 요소 id, 오류 문구], 빈 문구 = 통과
  const checks = [
    [nameInput, "task-name-error", !name ? "과제명을 입력하세요." : byteLength(name) > NAME_BYTES ? `너무 깁니다 (최대 ${NAME_BYTES}바이트, 한글 1자 = 3바이트).` : ""],
    [subjectInput, "task-subject-error", !subject ? "과목을 입력하세요." : byteLength(subject) > SUBJECT_BYTES ? `너무 깁니다 (최대 ${SUBJECT_BYTES}바이트, 한글 1자 = 3바이트).` : ""],
    [document.getElementById("task-type"), "task-type-error", rec.form.type ? "" : "유형을 고르세요."],
    [unitsInput, "task-units-error", unitsInput.value === "" ? "작업량을 입력하세요." : !Number.isInteger(units) || units < 1 || units > MAX_UNITS ? `1~${MAX_UNITS} 사이 정수로 입력하세요.` : ""],
    [document.getElementById("task-value"), "task-value-error", rec.form.value ? "" : "중요도를 고르세요."],
    [deadlineInput, "task-deadline-error", !deadline ? "마감 날짜와 시각을 입력하세요." : base && deadline <= base ? "기준 시각보다 뒤여야 합니다." : ""]
  ];
  let first = null;
  for (const [control, errorId, message] of checks) {
    setFieldError(control, document.getElementById(errorId), message);
    if (message && !first) first = control;
  }
  if (first) {
    (first.querySelector ? first.querySelector("button") || first : first).focus();
    return;
  }
  // 과제 50개 제한
  if (rec.tasks.length >= MAX_TASKS) {
    document.getElementById("tasks-note").textContent = `과제는 최대 ${MAX_TASKS}개입니다. 더 넣으려면 먼저 삭제하세요.`;
    return;
  }
  const task = { id: nextTaskId(), name, subject, type: rec.form.type, units, value: rec.form.value, deadline };
  rec.tasks.push(task);
  document.getElementById("tasks-note").textContent = `'${task.name}'을(를) 추가했습니다.`;
  nameInput.value = "";
  subjectInput.value = "";
  unitsInput.value = "1";
  nameInput.focus();
  renderRecTasks();
  markRecStale();
}

// web_run에 넘길 남은 양 [{id, s, l, sr, lr}], 한도 없는 쪽과 안 씀 AI는 null
function recQuotaPayload() {
  return data.ai.map((ai) => {
    const q = rec.quota.get(ai.id);
    return {
      id: ai.id,
      s: ai.sLimit >= 0 && !q.off ? Number(q.s) : null,
      l: ai.lLimit >= 0 && !q.off ? Number(q.l) : null,
      sr: q.off ? "" : engineTime(q.sr) || "",
      lr: q.off ? "" : engineTime(q.lr) || ""
    };
  });
}

// web_run에 넘길 과제 목록 (숫자도 문자열로)
function taskPayload(tasks) {
  return tasks.map((t) => ({ id: t.id, name: t.name, subject: t.subject, type: t.type, units: String(t.units), value: String(t.value), deadline: t.deadline }));
}

// 1단계 검사: 빈칸 → 범위 → 재설정 순서로 첫 문제 칸과 안내 문구 반환
function checkRecQuota() {
  const found = { missing: null, range: null, reset: null };
  for (const ai of data.ai) {
    const q = rec.quota.get(ai.id);
    const missing = missingSides(ai).length > 0;
    setCardMissing(ai, missing);
    if (missing && !found.missing) found.missing = document.getElementById(`r-${ai.id}-${missingSides(ai)[0]}`);
    // 안 씀 AI는 범위·재설정 검사 안 함
    if (q.off) continue;
    for (const side of sides(ai)) {
      const input = document.getElementById(`r-${ai.id}-${side}`);
      const msg = checkLeft(ai, side, q[side]);
      setFieldError(input, document.getElementById(`${input.id}-error`), msg);
      if (msg && !found.range) found.range = input;
      const reset = document.getElementById(`r-${ai.id}-${side}r`);
      const rmsg = checkReset(q[`${side}r`]);
      setFieldError(reset, document.getElementById(`${reset.id}-error`), rmsg);
      if (rmsg) {
        reset.closest("details").open = true;
        if (!found.reset) found.reset = reset;
      }
    }
  }
  // 빈칸 안내가 범위 오류보다 먼저
  if (found.missing) return { control: found.missing, message: MISSING_TEXT };
  if (found.range) return { control: found.range, message: "남은 양이 범위를 벗어났어요" };
  if (found.reset) return { control: found.reset, message: "재설정 시각을 확인하세요" };
  return null;
}

// 추천 받기 버튼 옆 안내
function setRecMessage(text) {
  document.getElementById("rec-message").textContent = text;
}

// web_run이 돌려준 입력 오류를 해당 칸이나 과제 안내에 표시
function applyRecErrors(errors) {
  const taskMessages = [];
  let first = null;
  for (const e of errors) {
    // scope: now = 기준 시각, ai = 남은 양·재설정, 그 밖 = 과제
    if (e.scope === "now") {
      setFieldError(recBase, recBaseError, e.message);
      first = first || recBase;
    } else if (e.scope === "ai") {
      const input = document.getElementById(`r-${e.id}-${e.field}`);
      const err = document.getElementById(`r-${e.id}-${e.field}-error`);
      if (input && err) {
        setFieldError(input, err, e.message);
        const details = input.closest("details");
        if (details) details.open = true;
        first = first || input;
      }
    } else {
      const t = rec.tasks.find((x) => x.id === e.id);
      taskMessages.push(`${t ? t.name : e.id}: ${e.message}`);
    }
  }
  if (taskMessages.length) document.getElementById("tasks-note").textContent = taskMessages.join(" / ");
  if (first) first.focus();
}

// 추천 받기: 입력 검사 후 web_run 실행, 결과를 rec state에 두고 render
async function runRec() {
  if (!checkRecBase()) {
    recBase.focus();
    setRecMessage("기준 시각을 입력하세요.");
    return;
  }
  // 모든 AI가 안 씀이면 엔진에 보내지 않음
  if (data.ai.every((ai) => rec.quota.get(ai.id).off)) {
    setRecMessage("쓸 AI를 하나 이상 남겨 주세요");
    document.getElementById("step-quota").scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "start" });
    return;
  }
  const bad = checkRecQuota();
  if (bad) {
    setRecMessage(bad.message);
    bad.control.scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "center" });
    bad.control.focus({ preventScroll: true });
    return;
  }
  // 과제 0개
  if (!rec.tasks.length) {
    setRecMessage("2단계에 과제를 하나 이상 넣으세요.");
    document.getElementById("step-tasks").scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "start" });
    return;
  }
  const input = {
    now: recBaseTime(),
    quota: recQuotaPayload(),
    tasks: rec.tasks.map((t) => ({ ...t })),
    off: new Set(data.ai.filter((ai) => rec.quota.get(ai.id).off).map((ai) => ai.id))
  };
  setBusy(1);
  setRecMessage("추천을 계산하는 중입니다...");
  try {
    // web_run 결과: ok, order(처리 순서), assign, unassigned(이유), quota(AI별 전/후 잔여), steps(단계 설명)
    const r = await engineRun(input);
    if (!r.ok) {
      setRecMessage(r.message || "입력을 확인하세요.");
      if (r.errors) applyRecErrors(r.errors);
      return;
    }
    rec.last = r;
    rec.lastInput = input;
    rec.stale = false;
    // runId가 바뀌면 알고리즘 보기가 새 결과로 다시 채움
    rec.runId++;
    setRecMessage("");
    renderRecResult();
    document.getElementById("step-result").scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "start" });
  } catch (err) {
    setRecMessage(`엔진 오류: ${err.message}`);
  } finally {
    setBusy(-1);
  }
}

// 처리 순서를 과제별로 묶음: 같은 AI는 단위를 합치고, 배정이 없던 과제는 뒤에
function recGroups(r, tasks) {
  const groups = new Map();
  for (const o of r.order) {
    if (!groups.has(o.id)) groups.set(o.id, { id: o.id, pieces: [], urgent: false, firstNo: o.no });
    const g = groups.get(o.id);
    const same = g.pieces.find((p) => p.ai === o.ai);
    if (same) same.units += Number(o.units);
    else g.pieces.push({ ai: o.ai, units: Number(o.units) });
    if (o.urgent) g.urgent = true;
  }
  const list = [...groups.values()];
  for (const t of tasks) if (!groups.has(t.id)) list.push({ id: t.id, pieces: [], urgent: false, firstNo: null });
  return list;
}

// 3단계 결과 카드 render: 배정 AI, 전부/일부/못 맡김, 먼저 하세요, 쉬운 이유
function renderRecResult() {
  const r = rec.last;
  const input = rec.lastInput;
  const left = new Map(r.unassigned.map((u) => [u.id, u]));
  const groups = recGroups(r, input.tasks);
  const list = document.getElementById("rec-result-list");
  let full = 0;
  let part = 0;
  let none = 0;
  list.replaceChildren(...groups.map((g, i) => {
    const task = input.tasks.find((t) => t.id === g.id);
    const type = typeInfo(task.type);
    const u = left.get(g.id);
    const remain = u ? Number(u.left.split("/")[0]) : 0;
    // 배정 없음 = none, 남은 단위 있음 = part, 나머지 = full
    const status = !g.pieces.length ? "none" : remain > 0 ? "part" : "full";
    if (status === "full") full++;
    else if (status === "part") part++;
    else none++;
    const card = el("article", `rec-result is-${status}${g.urgent ? " is-urgent" : ""}`);
    const title = el("h4");
    title.append(el("span", "rec-no", `${i + 1}.`), document.createTextNode(` ${task.name} → `));
    if (g.pieces.length) title.append(el("strong", "", g.pieces.map((p) => `${aiName(p.ai)} ${p.units}단위`).join(" + ")));
    else title.append(el("strong", "", "맡길 AI 없음"));
    card.append(title);
    card.append(el("p", "rec-meta", `${task.subject} · ${type.name} ${task.units}단위 (1단위 = ${type.unit}) · 중요도 ${task.value} · 마감 ${task.deadline}`));
    const line = el("p", "rec-status");
    const statusText = status === "full" ? "전부 맡김" : status === "part" ? `일부만 맡김 (${remain}단위 남음)` : "맡기지 못함";
    line.append(el("span", `badge badge-${status}`, statusText));
    if (g.urgent) line.append(el("span", "flag", "먼저 하세요"), el("span", "rec-urgent-text", "AI 한도가 다시 차기 전에 마감"));
    card.append(line);
    if (u) card.append(el("p", "rec-reason", `못 맡긴 이유: ${EASY_REASON[u.reason] || u.reason}`));
    const why = el("button", "link-button", "왜 이렇게 나왔는지 보기");
    why.type = "button";
    why.dataset.engine = "";
    why.addEventListener("click", () => showWhy(g.id));
    card.append(why);
    return card;
  }));
  document.getElementById("rec-stat-full").textContent = `${full}개`;
  document.getElementById("rec-stat-part").textContent = `${part}개`;
  document.getElementById("rec-stat-none").textContent = `${none}개`;
  document.getElementById("rec-stat-score").textContent = `${r.total}점`;
  document.getElementById("rec-summary").textContent = `전체 과제 ${groups.length}개 · 기준 시각 ${r.now}`;
  renderRecBars(r, input);
  document.getElementById("rec-stale").hidden = true;
  const box = document.getElementById("rec-results");
  box.classList.remove("is-stale");
  box.hidden = false;
  setBusy(0);
}

// 남는 양 막대: 이번에 쓴 AI를 위로, 안 쓴 AI는 흐리게, 안 씀 AI는 뺌
function renderRecBars(r, input) {
  const box = document.getElementById("rec-bars");
  const shown = r.quota.filter((q) => aiById(q.id) && !input.off.has(q.id));
  const ordered = [...shown.filter((q) => q.used), ...shown.filter((q) => !q.used)];
  const rows = [];
  for (const q of ordered) {
    const ai = aiById(q.id);
    for (const side of sides(ai)) {
      const limit = side === "s" ? q.sLimit : q.lLimit;
      const before = side === "s" ? q.sBeforeNum : q.lBeforeNum;
      const after = side === "s" ? q.sAfterNum : q.lAfterNum;
      const beforeText = side === "s" ? q.sBefore : q.lBefore;
      const afterText = side === "s" ? q.sAfter : q.lAfter;
      const line = el("div", `rec-bar-row${q.used ? " is-used" : " is-idle"}`);
      line.append(el("span", "rec-bar-name", `${aiName(q.id)} · ${sideName(ai, side)}${q.used ? "" : " (이번엔 안 씀)"}`));
      const bar = el("div", "rec-bar");
      bar.setAttribute("role", "img");
      bar.setAttribute("aria-label", `${aiName(q.id)} ${sideName(ai, side)}: ${beforeText}에서 ${afterText}로, 한도 ${limit} ${ai.unit}`);
      const b = el("span", "rec-bar-before");
      b.style.width = `${limit > 0 ? Math.max(0, Math.min(100, (before / limit) * 100)) : 0}%`;
      const a = el("span", "rec-bar-after");
      a.style.width = `${limit > 0 ? Math.max(0, Math.min(100, (after / limit) * 100)) : 0}%`;
      bar.append(b, a);
      line.append(bar, el("span", "rec-bar-text", `${beforeText} → ${afterText} / ${limit} ${ai.unit}`));
      rows.push(line);
    }
  }
  if (!rows.length) rows.push(el("p", "rec-meta", "모든 AI를 '안 씀'으로 표시했습니다."));
  box.replaceChildren(...rows);
}

// '안 씀' AI의 한도를 -2(main.c의 "불가")로 바꾼 ai.csv 문자열
// 잔여 0으로 보내면 엔진이 "한도 부족"으로 판정해 원래 이유(측정 데이터 없음 등)가 가려지므로 후보에서 아예 뺌
function aiCsvWithout(off) {
  const { header, records } = parseCSV(data.csv.ai);
  const cell = (v) => (/[",\r\n]/.test(v) ? `"${v.replace(/"/g, '""')}"` : v);
  const lines = [header.map(cell).join(",")];
  for (const item of records) {
    const copy = { ...item };
    // 짧은·긴 한도 모두 불가로
    if (off.has(copy.ai_id)) {
      copy.short_limit = "-2";
      copy.long_limit = "-2";
    }
    lines.push(header.map((h) => cell(copy[h] ?? "")).join(","));
  }
  return lines.join("\n") + "\n";
}

// web_load로 '안 씀' 목록에 맞는 ai.csv를 다시 읽힘 (시연·기본 모드는 빈 목록 = 원본)
async function engineFor(off) {
  const key = [...(off || [])].sort().join(",");
  // 이미 같은 목록으로 읽혀 있으면 생략
  if (key === loadedOff) return;
  // web_load(ai, types, profiles CSV) → ok, ai·types·profiles 목록
  const load = await engineCall("web_load", key ? aiCsvWithout(off) : data.csv.ai, data.csv.types, data.csv.profiles);
  if (!load.ok) throw new Error(load.message || "데이터를 다시 불러오지 못했습니다");
  loadedOff = key;
}

// 엔진 데이터를 입력의 '안 씀' 목록에 맞춘 뒤 web_run(기준 시각, 남은 양 JSON, 과제 JSON) 호출
async function engineRun(input) {
  await engineFor(input.off);
  return engineCall("web_run", input.now, JSON.stringify(input.quota), JSON.stringify(taskPayload(input.tasks)));
}

// 엔진 설명 글의 "세션/주간"을 화면 용어 "짧은/긴 한도"로 바꿔 표시 (엔진 출력 자체는 그대로)
function sideWords(text) {
  let value = String(text).replace(/세션/g, "짧은 한도").replace(/주간/g, "긴 한도");
  // AI id → 이름: 뒤따르는 공백까지 함께 바꿔 원래 칸 너비(id + 공백)를 유지, 넘치면 공백 1칸만 남김
  for (const ai of data.ai) {
    const name = aiName(ai.id);
    value = value.replace(new RegExp(`\\b${ai.id}\\b( *)`, "g"), (match, pad) => {
      if (!pad) return name;
      return name + " ".repeat(Math.max(1, match.length - textWidth(name)));
    });
  }
  return value.replace(/\bgrade\b/g, "추천 등급").replace(/\bcost\b/g, "소모량");
}

// 고정폭 글꼴에서 보이는 너비: 한글 등 전각 문자는 2칸 (main.c charWidth와 같은 범위)
function textWidth(text) {
  let w = 0;
  for (const ch of text) {
    const cp = ch.codePointAt(0);
    const wide = (cp >= 0x1100 && cp <= 0x115f) || (cp >= 0x2e80 && cp <= 0xa4cf) || (cp >= 0xac00 && cp <= 0xd7a3) ||
      (cp >= 0xf900 && cp <= 0xfaff) || (cp >= 0xff00 && cp <= 0xff60) || cp >= 0x1f300;
    w += wide ? 2 : 1;
  }
  return w;
}

// 시나리오 비교 표 한 줄 요약
function compareOf(r) {
  return {
    now: r.now,
    total: r.total,
    assigned: r.assignedTasks,
    unassigned: r.unassignedTasks,
    aiUsed: r.aiUsed,
    ais: r.quota.filter((q) => q.used).map((q) => aiName(q.id))
  };
}

// 추천 받기의 마지막 입력·결과를 엔진 재실행 없이 알고리즘 보기에 채움
function showRecInAlgo() {
  algo.input = { label: "rec", now: rec.lastInput.now, quota: rec.lastInput.quota, tasks: rec.lastInput.tasks, off: rec.lastInput.off };
  algo.last = rec.last;
  algo.recRun = rec.runId;
  algo.compare.rec = compareOf(rec.last);
  renderAlgoRun();
  renderAlgoHeader();
  setBusy(0);
}

// 알고리즘 보기 위쪽: 예시 입력 한 줄과 안내 문구
function renderAlgoHeader() {
  const line = document.getElementById("algo-input-line");
  const banner = document.getElementById("algo-banner");
  const input = algo.input;
  if (!input || !algo.last) {
    line.textContent = "불러오는 중입니다";
    banner.hidden = true;
    return;
  }
  if (input.label === "rec") line.textContent = `예시 입력: 추천 받기 (기준 시각 ${algo.last.now}, 과제 ${input.tasks.length}개)`;
  else line.textContent = `예시 입력: ${input.label === "demo" ? "시연 시나리오" : "최대치 비교"} (기준 시각 ${algo.last.now}, ${input.label === "demo" ? "데모 값" : "전부 최대치"}, 예시 작업 ${input.tasks.length}개)`;
  let message = "";
  // 추천 받기 입력이 결과 뒤에 바뀜 / 추천 전이라 시연을 보여 줌
  if (input.label === "rec" && rec.stale) message = "추천 받기 입력이 바뀌었어요. 추천 받기를 다시 누르면 여기도 갱신돼요";
  else if (!rec.last && input.label === "demo") message = "아직 추천을 받지 않아 시연 시나리오를 보여주고 있어요";
  banner.textContent = message;
  banner.hidden = !message;
}

// 알고리즘 보기 자동 채우기: 새 추천 결과 → 없으면 시연 시나리오
// 처음 열 때만 기본 모드 예제와 검증 4종을 자동 실행
async function openAlgo() {
  if (!ready) return;
  // 아직 안 본 추천 결과가 있으면 그것으로
  if (rec.last && algo.recRun !== rec.runId) showRecInAlgo();
  // 보여 줄 결과가 없으면 시연 시나리오
  else if (!algo.last) {
    algo.input = scenarioInput("demo");
    await runAlgo();
  }
  renderAlgoHeader();
  // 검증은 입력과 무관하므로 처음 한 번만
  if (algo.opened) return;
  algo.opened = true;
  await runBasic("example");
  await runVerify("all", true);
}

// 왜 이렇게 나왔는지 보기: 추천 결과를 알고리즘 보기에 채우고 그 과제의 단계 설명을 펼침
function showWhy(taskId) {
  showRecInAlgo();
  showPage(document.getElementById("tab-algo"), false);
  const rows = [...document.querySelectorAll(`#order-card tr.step-row[data-task="${taskId}"]`)];
  for (const tr of rows) tr.querySelector(".row-toggle").click();
  // 배정이 없던 과제는 미처리 작업 행으로
  const target = rows[0] || document.querySelector(`#unassigned-card tr[data-task="${taskId}"]`) || document.getElementById("unassigned-card");
  target.classList.add("is-target");
  target.scrollIntoView({ behavior: "auto", block: "start" });
}

// 시연 입력: 2026-12-01 14:00 + 예시 작업(원래 마감) + 데모 값 또는 최대치, 안 씀 없음
function scenarioInput(label) {
  const quota = data.ai.map((ai) => ({
    id: ai.id,
    s: ai.sLimit >= 0 ? (label === "demo" ? ai.demoS : ai.sLimit) : null,
    l: ai.lLimit >= 0 ? (label === "demo" ? ai.demoL : ai.lLimit) : null,
    sr: "",
    lr: ""
  }));
  return { label, now: DEMO_NOW, quota, tasks: exampleTasksAsIs(), off: new Set() };
}

// 알고리즘 보기에서 다른 입력(시연·최대치)으로 web_run 실행
async function runAlgo() {
  const input = algo.input;
  let ok = false;
  const stateEl = document.getElementById("algo-state");
  setBusy(1);
  stateEl.textContent = `실행 중: ${SCENARIO_NAMES[input.label]}...`;
  document.getElementById("algo-input-line").textContent = `불러오는 중: ${SCENARIO_NAMES[input.label]}`;
  try {
    const r = await engineRun(input);
    if (!r.ok) {
      const detail = (r.errors || []).map((e) => `${e.id} ${e.field}: ${e.message}`).join(" / ");
      stateEl.textContent = `${r.message || "입력 오류"} ${detail}`;
      return;
    }
    algo.last = r;
    algo.compare[input.label] = compareOf(r);
    stateEl.textContent = `${SCENARIO_NAMES[input.label]}으로 바꿨습니다 · 추천 점수 ${r.total}점`;
    renderAlgoRun();
    renderAlgoHeader();
    ok = true;
  } catch (err) {
    stateEl.textContent = `엔진 오류: ${err.message}`;
  } finally {
    setBusy(-1);
  }
  return ok;
}

// 지금까지 본 입력들의 결과 비교 표
function renderCompare() {
  const box = document.getElementById("scenario-compare");
  const keys = ["demo", "max", "rec"].filter((key) => algo.compare[key]);
  if (!keys.length) {
    box.hidden = true;
    return;
  }
  box.replaceChildren(el("p", "table-note", "지금까지 본 입력의 결과 비교"),
    simpleTable("시나리오 비교", ["시나리오", "기준 시각", "추천 점수", "배분 작업 수", "미처리 작업 수", "사용 AI 수", "사용 AI"],
      keys.map((key) => {
        const c = algo.compare[key];
        return row([SCENARIO_NAMES[key], c.now, c.total, String(c.assigned), String(c.unassigned), String(c.aiUsed), c.ais.join(", ")]);
      })));
  box.hidden = false;
}

// 알고리즘 보기 표 render: 요약, 처리 순서(행 펼침 설명), AI별 배분, 한도 전/후, 미처리
function renderAlgoRun() {
  const r = algo.last;
  const summaryParts = cardParts(document.getElementById("run-summary-card"));
  fillMetrics(summaryParts.metrics, [
    ["추천 점수", `${r.total}점`],
    ["배분 작업 수", String(r.assignedTasks)],
    ["미처리 작업 수", String(r.unassignedTasks), r.unassignedTasks > 0],
    ["사용 AI 수", String(r.aiUsed)],
    ["기준 시각", r.now]
  ]);
  summaryParts.empty.hidden = true;

  const orderParts = cardParts(document.getElementById("order-card"));
  if (!r.order.length) showEmpty(orderParts, "배분된 작업 없음");
  else {
    const rows = [];
    const seen = new Set();
    r.order.forEach((o, i) => {
      const detailId = `step-${o.no}`;
      const toggle = el("button", "row-toggle");
      toggle.type = "button";
      toggle.setAttribute("aria-expanded", "false");
      toggle.setAttribute("aria-controls", detailId);
      toggle.setAttribute("aria-label", `${o.no}번째 선택 설명 펼치기`);
      toggle.append(el("span", "row-toggle-mark", "▸"), document.createTextNode(String(o.no)));
      // 같은 작업의 두 번째 줄부터 "(이어서)"
      const again = seen.has(o.id);
      seen.add(o.id);
      const ratio = Number(o.ratio);
      const eff = Number(o.eff);
      // 소모 비율은 %, 선택시점효율은 소수 1자리, 마감 임박만 배지
      const tr = row([toggle, `${o.id} ${o.name}${again ? " (이어서)" : ""}`, o.urgent ? el("span", "flag", "마감 임박") : "", `${(ratio * 100).toFixed(1)}%`, Number.isFinite(eff) ? eff.toFixed(1) : o.eff, aiLabel(o.ai), o.units], o.urgent);
      tr.classList.add("step-row");
      tr.dataset.task = o.id;
      const detail = el("tr", "step-detail");
      detail.id = detailId;
      detail.hidden = true;
      const td = el("td");
      td.colSpan = 7;
      td.append(el("pre", "explain-text", sideWords(r.steps[i] || "설명 없음")));
      detail.append(td);
      const flip = () => {
        const open = toggle.getAttribute("aria-expanded") !== "true";
        toggle.setAttribute("aria-expanded", String(open));
        toggle.setAttribute("aria-label", `${o.no}번째 선택 설명 ${open ? "접기" : "펼치기"}`);
        detail.hidden = !open;
      };
      toggle.addEventListener("click", (event) => {
        event.stopPropagation();
        flip();
      });
      tr.addEventListener("click", (event) => {
        if (!event.target.closest("button")) flip();
      });
      rows.push(tr, detail);
    });
    orderParts.tbody.replaceChildren(...rows);
    orderParts.table.hidden = false;
    orderParts.empty.hidden = true;
  }

  const assignParts = cardParts(document.getElementById("assign-card"));
  if (!r.assign.length) showEmpty(assignParts, "배분된 작업 없음");
  else fillTable(assignParts, r.assign, (a) => row([`${a.id} ${a.name}`, aiLabel(a.ai), a.units, a.sAfter, a.lAfter]));

  const quotaParts = cardParts(document.getElementById("quota-card"));
  const offNow = (algo.input && algo.input.off) || new Set();
  // 안 씀 AI는 엔진 값(불가) 대신 "안 씀"
  fillTable(quotaParts, r.quota, (q) => offNow.has(q.id)
    ? row([aiLabel(q.id), "안 씀", "안 씀", "안 씀", "안 씀", ""])
    : row([aiLabel(q.id), q.sBefore, q.sAfter, q.lBefore, q.lAfter, q.used ? "O" : ""]));

  renderCompare();

  const unParts = cardParts(document.getElementById("unassigned-card"));
  fillMetrics(unParts.metrics, REASONS.map((reason) => [reason, `${r.unassigned.filter((u) => u.reason === reason).length}건`]));
  if (!r.unassigned.length) showEmpty(unParts, "처리하지 못한 작업 없음");
  else fillTable(unParts, r.unassigned, (u) => {
    // 이유는 회색 글자, 주황 배경은 쓰지 않음
    const tr = row([`${u.id} ${u.name}`, u.left, el("span", "cell-note", u.reason)]);
    tr.dataset.task = u.id;
    return tr;
  });
}

// profiles.csv 등급·소모량 표 render: 행 = 유형, 열 = AI
function renderProfiles() {
  const card = document.getElementById("profile-card");
  const parts = cardParts(card);
  const head = card.querySelector("thead tr");
  head.replaceChildren(el("th", "", "유형 \\ AI"), ...data.ai.map((ai) => {
    const th = el("th", "", aiName(ai.id));
    th.scope = "col";
    th.append(el("small", "profile-id", `(${ai.id})`));
    return th;
  }));
  const gradeText = { 2: "추천", 1: "가능", 0: "불가" };
  fillTable(parts, data.types, (t) => {
    const tr = el("tr");
    const th = el("th", "", `${t.name}`);
    th.scope = "row";
    th.append(el("small", "profile-id", `1단위 = ${t.unit}`));
    tr.append(th);
    for (const ai of data.ai) {
      const p = data.profiles.find((x) => x.type === t.code && x.ai === ai.id);
      const td = el("td", `profile-cell grade-${p ? p.grade : "none"}`);
      if (!p) {
        td.textContent = "-";
      } else {
        td.append(el("strong", "", gradeText[p.grade] || String(p.grade)));
        // 불가(0)는 소모량 생략, 측정 없는 쪽(-1)은 "모름"
        if (p.grade > 0) {
          const costs = sides(ai).map((side) => {
            const c = side === "s" ? p.sCost : p.lCost;
            return `${side === "s" ? "짧은" : "긴"} ${c < 0 ? "모름" : c}`;
          });
          td.append(el("span", "", costs.join(" · ")));
        }
      }
      tr.append(td);
    }
    return tr;
  });
}

// 마지막 검증의 콘솔 출력
function showLog(text) {
  const pre = document.getElementById("log-text");
  const parts = cardParts(document.getElementById("log-card"));
  pre.textContent = text;
  pre.hidden = !text;
  parts.empty.hidden = !!text;
}

// 무작위 비교 100회 결과 (greedy vs 마감 무시 vs 완전 탐색)
function renderRandom(d) {
  const metrics = cardParts(document.getElementById("verify-metrics-card"));
  fillMetrics(metrics.metrics, [
    ["평균 달성률 (그리디)", d.avg],
    ["평균 달성률 (마감 무시)", d.avgIgnore],
    ["최소 달성률 (그리디)", d.min],
    ["100%인 개수 (그리디)", `${d.full} / ${d.tests}`],
    ["100% 초과 개수", String(d.over + d.overIgnore), d.over + d.overIgnore > 0],
    ["기본 모드 위반", String(d.basicViolations), d.basicViolations > 0],
    ["미달 원인: 마감 우선", `${d.causeDeadline}건`],
    ["미달 원인: 정수·순서", `${d.causeInteger}건`],
    ["미달 원인: 기타", `${d.causeOther}건`],
    ["최소 달성률 (마감 무시)", d.minIgnore]
  ]);
  metrics.empty.hidden = true;
  filteredTable("verify-card", d.rows, (r) => r.below, "100% 미만", "100% 미만만 보기", (r) =>
    row([String(r.no), r.greedy, r.ignore, r.best, rateCell(r.rate), rateCell(r.rateIgnore), r.cause]));
  const failText = document.getElementById("fail-text");
  const failParts = cardParts(document.getElementById("fail-card"));
  if (d.failNo > 0 && d.failDetail) {
    failText.textContent = d.failDetail;
    failText.hidden = false;
    failParts.empty.hidden = true;
  } else {
    failText.hidden = true;
    showEmpty(failParts, "그리디가 100%에 못 미친 테스트가 없습니다");
  }
}

// 문제 행만 먼저 보여 주는 표: 문제 행이 없으면 앞 10줄, 전체 보기 토글
function filteredTable(cardId, rows, pick, label, backLabel, buildRow) {
  const card = document.getElementById(cardId);
  const parts = cardParts(card);
  const bar = card.querySelector(".filter-bar");
  const note = bar.querySelector(".toolbar-note");
  const toggle = bar.querySelector("button");
  const picked = rows.filter(pick);
  const short = picked.length ? picked : rows.slice(0, 10);
  let all = false;
  const draw = () => {
    fillTable(parts, all ? rows : short, buildRow);
    note.textContent = `${label} ${picked.length}개 / 전체 ${rows.length}개${!all && !picked.length ? " · 앞 10줄 표시" : ""}`;
    toggle.textContent = all ? (picked.length ? backLabel : "앞 10줄만 보기") : "전체 보기";
    toggle.setAttribute("aria-pressed", String(all));
  };
  toggle.onclick = () => {
    all = !all;
    draw();
  };
  bar.hidden = false;
  draw();
}

// 동률 고정 테스트 (tie-break)
function renderTie(rows) {
  fillTable(cardParts(document.getElementById("tie-card")), rows, (r) =>
    row([r.case, r.desc, r.ratio, r.load, r.expect, r.got, r.ok ? "O" : el("span", "rate-low", "X")]));
}

// 반례: 현실 모드 vs 마감 무시 greedy
function renderCounter(d) {
  const box = document.getElementById("counterexample");
  box.replaceChildren(el("p", "", d.text), el("p", "", `기대 결과와 ${d.ok ? "일치 (O)" : "불일치 (X)"}`));
  box.hidden = false;
  fillTable(cardParts(document.getElementById("counter-card")), d.rows, (r) =>
    row([r.mode, r.first, r.firstValue, r.second, r.secondValue, r.total, String(r.missed)], r.missed > 0));
}

// DP 비교와 정수 greedy < DP 사례
function renderDp(d) {
  const parts = cardParts(document.getElementById("dp-card"));
  fillMetrics(parts.metrics, [
    ["분할 ≥ DP ≥ 정수 위반", `${d.violations} / ${d.tests}`, d.violations > 0],
    ["정수 그리디/DP 평균", d.avg],
    ["정수 그리디/DP 최소", d.min],
    ["DP와 같은 개수", `${d.equal} / ${d.tests}`]
  ]);
  document.getElementById("dp-formula").hidden = false;
  filteredTable("dp-card", d.rows, (r) => !r.ok, "순서 위반", "위반만 보기", (r) =>
    row([String(r.no), String(r.n), String(r.W), r.frac, r.dp, r.intGreedy, rateCell(r.rate), r.ok ? "O" : el("span", "rate-low", "X")]));

  const card = document.getElementById("dp-example-card");
  const box = document.getElementById("dp-example");
  if (!d.example) {
    card.hidden = true;
    return;
  }
  const ex = d.example;
  document.getElementById("dp-example-tag").textContent = `테스트 ${d.exampleNo} · 자원 W = ${ex.W}`;
  const items = simpleTable("작업 정보", ["작업", "단위 u", "중요도 v", "소모 c", "효율 v/c"],
    ex.items.map((it) => row([it.id, String(it.units), it.value, String(it.cost), it.eff])));
  const headers = ["i \\ w"];
  for (let w = 0; w <= ex.W; w++) headers.push(String(w));
  const dpRows = ex.table.map((cells, i) => row([i === 0 ? "0 -" : `${i} ${ex.items[i - 1].id}`, ...cells.map(String)]));
  const table = simpleTable("DP 표 dp[i][w]", headers, dpRows);
  table.classList.add("dp-table");
  const compare = simpleTable("효율 순서로 비교", ["작업", "효율", "정수 그리디", "DP", "분할 그리디"],
    ex.compare.map((c) => row([c.id, c.eff, String(c.intGreedy), String(c.dp), c.frac], c.intGreedy !== c.dp)));
  const changes = ex.compare.filter((c) => c.intGreedy !== c.dp).map((c) => `${c.id} ${c.intGreedy}→${c.dp}`).join(", ");
  box.replaceChildren(
    el("p", "table-note", "작업 정보"), items,
    el("p", "table-note", "DP 표 dp[i][w]: 행 i = i번째 작업까지 고려, 열 w = 쓸 수 있는 자원, 칸 = 최대 가치"), table,
    el("p", "table-note", "효율 순서로 비교 (단위 수)"), compare,
    el("div", "counter-text", `총가치: 분할 그리디 ${ex.frac}, DP ${ex.dp}, 정수 그리디 ${ex.intGreedy}. 정수 그리디는 효율 순서대로 넣을 수 있는 만큼 넣고 지나가서 자원 ${ex.restGreedy}가 남았고, 이 자원으로는 덜 넣은 작업을 1단위도 더 넣을 수 없음. DP는 단위 조합을 바꿔 (${changes}) 남는 자원을 ${ex.restDp}로 줄임.`)
  );
  card.hidden = false;
}

// 실행 시간 측정 표, 시간 초과는 회색 글자
function renderTime(rows) {
  fillTable(cardParts(document.getElementById("time-card")), rows, (r) =>
    row([String(r.n), r.greedy, r.dp, r.timeout ? el("span", "cell-note", r.brute) : r.brute, rateCell(r.rate)]));
}

// 검증 실행: web_verify(항목) → 항목별 결과 JSON과 콘솔 출력(log)
async function runVerify(part, auto) {
  // all = 실행 시간 측정을 뺀 네 항목
  const parts = part === "all" ? ["random", "tie", "counter", "dp"] : [part];
  const stateEl = document.getElementById("verify-state");
  const logs = [];
  const started = performance.now();
  let label = "";
  const tick = () => {
    stateEl.textContent = `${label} ${Math.floor((performance.now() - started) / 1000)}초 지남`;
  };
  // 실행 시간 측정은 약 20초라 1초마다 경과 초 갱신
  const timer = setInterval(tick, 1000);
  setBusy(1);
  try {
    for (let i = 0; i < parts.length; i++) {
      const p = parts[i];
      label = `실행 중: ${VERIFY_NAMES[p]}${parts.length > 1 ? ` (${i + 1}/${parts.length})` : ""}...`;
      tick();
      // web_verify는 main.c 내부 사례로 돌아 입력과 무관
      const r = await engineCall("web_verify", p);
      if (!r.ok) throw new Error(r.message);
      if (r.log) logs.push(r.log);
      if (p === "random") renderRandom(r.random);
      else if (p === "tie") renderTie(r.tie);
      else if (p === "counter") renderCounter(r.counter);
      else if (p === "dp") renderDp(r.dp);
      else if (p === "time") renderTime(r.time);
    }
    clearInterval(timer);
    stateEl.textContent = `${auto ? "자동 실행 완료" : "완료"}: ${parts.map((p) => VERIFY_NAMES[p]).join(", ")} (${((performance.now() - started) / 1000).toFixed(1)}초)`;
    // 자동 실행 때는 스크롤하지 않음
    const target = auto ? null : document.getElementById(VERIFY_CARDS[part]);
    if (target) target.scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "start" });
  } catch (err) {
    stateEl.textContent = `오류: ${err.message}`;
  } finally {
    clearInterval(timer);
    showLog(logs.join("\n"));
    setBusy(-1);
  }
}

// 기본 모드 AI 버튼
function renderBasicChoices() {
  const box = document.getElementById("basic-choices");
  for (const button of box.querySelectorAll("[data-basic]:not([data-basic='example'])")) button.remove();
  for (const ai of data.ai) {
    const button = el("button", "choice-button", aiLabel(ai.id));
    button.type = "button";
    button.dataset.basic = ai.id;
    button.dataset.engine = "";
    box.append(button);
  }
}

// 기본 모드(분할 배낭): 예제는 바로, AI는 보고 있는 입력으로 web_run 후 web_basic
async function runBasic(arg) {
  const card = document.getElementById("basic-card");
  const parts = cardParts(card);
  const note = document.getElementById("basic-note");
  const excluded = document.getElementById("basic-excluded");
  setBusy(1);
  try {
    // web_basic은 마지막 web_run state를 쓰므로 보고 있는 입력으로 먼저 다시 실행
    if (arg !== "example") {
      const again = await engineRun(algo.input);
      if (!again.ok) throw new Error(again.message || "입력 오류");
    }
    // web_basic("example" 또는 ai_id) → AI, 자원, 순위별 배분, 빠진 작업
    const r = await engineCall("web_basic", arg);
    if (!r.ok) {
      note.textContent = r.message;
      parts.metrics.hidden = true;
      excluded.hidden = true;
      showEmpty(parts, "결과 없음");
      return;
    }
    note.textContent = arg === "example"
      ? "예제: 자원 10, A(단위 3, 가치 6, 소모 2), B(단위 4, 가치 4, 소모 2), C(단위 2, 가치 3, 소모 3)"
      : `${SCENARIO_NAMES[algo.input.label]} 입력(기준 시각 ${algo.last.now})의 잔여량과 작업 기준. 효율 = 중요도 / 단위당 소모`;
    if (arg === "example") note.textContent += ". AI 버튼을 누르면 위에서 보고 있는 입력으로 계산합니다";
    fillMetrics(parts.metrics, [["AI", arg === "example" ? "예제 AI" : aiLabel(r.ai)], ["자원", sideWords(r.side)], ["총가치", r.total], ["사용 자원", r.used]]);
    if (!r.order.length) showEmpty(parts, "대상 작업 없음");
    else fillTable(parts, r.order, (o) => row([String(o.rank), `${o.id} ${o.name}`, String(o.units), o.value, o.cost, o.eff, o.amount, o.gain, o.rest, o.note === "전부" ? o.note : el("span", "cell-note", o.note)]));
    if (r.excluded.length) {
      excluded.replaceChildren(el("p", "table-note", "대상에서 빠진 작업"),
        simpleTable("대상에서 빠진 작업", ["작업", "이유"], r.excluded.map((x) => row([`${x.id} ${x.name}`, sideWords(x.reason)]))));
      excluded.hidden = false;
    } else {
      excluded.hidden = true;
    }
  } catch (err) {
    note.textContent = `엔진 오류: ${err.message}`;
  } finally {
    setBusy(-1);
  }
}

const tabList = document.querySelector(".tabs");
const tabs = Array.from(tabList.querySelectorAll('[role="tab"]'));

// 페이지 전환: 떠나는 페이지 스크롤 저장, 들어갈 페이지 스크롤 복원, 알고리즘 보기는 자동 채우기
function showPage(selected, focus) {
  const current = tabs.find((tab) => !document.getElementById(tab.getAttribute("aria-controls")).hidden);
  if (current) pageScroll[current.getAttribute("aria-controls")] = window.scrollY;
  for (const tab of tabs) {
    const active = tab === selected;
    tab.setAttribute("aria-selected", String(active));
    tab.tabIndex = active ? 0 : -1;
    document.getElementById(tab.getAttribute("aria-controls")).hidden = !active;
  }
  for (const node of document.querySelectorAll(".is-target")) node.classList.remove("is-target");
  if (focus !== false) selected.focus({ preventScroll: true });
  window.scrollTo(0, current === selected ? window.scrollY : pageScroll[selected.getAttribute("aria-controls")] || 0);
  if (selected.id === "tab-algo") openAlgo();
}

tabList.addEventListener("click", (event) => {
  const tab = event.target.closest('[role="tab"]');
  if (tab) showPage(tab);
});

// 화살표·Home·End로 메뉴 이동
tabList.addEventListener("keydown", (event) => {
  const current = tabs.indexOf(event.target);
  if (current < 0) return;
  let next;
  switch (event.key) {
    case "ArrowDown":
    case "ArrowRight": next = (current + 1) % tabs.length; break;
    case "ArrowUp":
    case "ArrowLeft": next = (current - 1 + tabs.length) % tabs.length; break;
    case "Home": next = 0; break;
    case "End": next = tabs.length - 1; break;
    default: return;
  }
  event.preventDefault();
  showPage(tabs[next]);
});

// 시작: file:// 확인, 고정 데이터 fetch, web_load, localStorage 복원, 첫 render
async function start() {
  recBase.value = inputTime(new Date());
  // file://에서는 fetch와 worker가 막히므로 로컬 서버 안내만 표시
  if (location.protocol === "file:" || !worker) {
    document.getElementById("file-warning").hidden = false;
    setStatus("로컬 서버로 열어야 합니다 (예: python -m http.server 8000 --directory ui)");
    return;
  }
  document.getElementById("task-units").value = "1";
  setDeadlineDefault(true);
  renderValueChoices();
  let texts;
  try {
    texts = await Promise.all(DATA_FILES.map(async (name) => {
      const res = await fetch(`./data/${name}`);
      if (!res.ok) throw new Error(`${name} (${res.status})`);
      return res.text();
    }));
  } catch (err) {
    setStatus(`고정 데이터를 불러오지 못했습니다: ${err.message}. ui 폴더를 로컬 서버로 열었는지 확인하세요.`);
    return;
  }
  const [aiCsv, typesCsv, profilesCsv, tasksCsv] = texts;
  data.csv = { ai: aiCsv, types: typesCsv, profiles: profilesCsv };
  let load;
  try {
    // web_load → AI(한도·주기·데모 잔여), 유형, 등급·소모량
    load = await engineCall("web_load", aiCsv, typesCsv, profilesCsv);
  } catch (err) {
    setStatus(`엔진 오류: ${err.message}`);
    return;
  }
  if (!load.ok) {
    setStatus(`${load.message} ${load.log || ""}`);
    return;
  }
  data.ai = load.ai;
  data.types = load.types;
  data.profiles = load.profiles;
  data.exampleTasks = parseCSV(tasksCsv).records;
  for (const ai of data.ai) rec.quota.set(ai.id, { s: "", l: "", sr: "", lr: "", off: false });
  // 저장된 추천 받기 입력 복원
  loadRec();
  setDeadlineDefault(true);
  document.getElementById("help-units").textContent = ` (${data.types.map((t) => `${t.name} = ${t.unit}`).join(", ")})`;
  renderRecAi();
  renderTypeChoices();
  renderRecTasks();
  renderProfiles();
  renderBasicChoices();
  ready = true;
  setBusy(0);
  setStatus(`엔진 준비 완료 · AI ${data.ai.length}개 · 과제 유형 ${data.types.length}개`);
  // 준비 전에 알고리즘 보기를 열었으면 지금 채움
  if (!document.getElementById("page-algo").hidden) openAlgo();
}

// 이벤트 연결
recBase.addEventListener("input", () => {
  checkRecBase();
  setDeadlineDefault(false);
  markRecStale();
});
document.getElementById("task-deadline").addEventListener("input", (event) => {
  event.target.dataset.touched = "1";
});
document.getElementById("hide-unused-ai").addEventListener("change", (event) => {
  document.getElementById("rec-ai-list").classList.toggle("hide-off", event.target.checked);
});
document.getElementById("fill-max").addEventListener("click", fillMax);
document.getElementById("fill-demo").addEventListener("click", fillDemo);
document.getElementById("reset-inputs").addEventListener("click", resetInputs);
document.getElementById("load-example").addEventListener("click", loadExample);
document.getElementById("task-form").addEventListener("submit", submitTask);
document.getElementById("rec-run").addEventListener("click", runRec);
for (const label of ["demo", "max"]) {
  document.getElementById(`scenario-${label}`).addEventListener("click", () => {
    algo.input = scenarioInput(label);
    runAlgo();
  });
}
document.getElementById("scenario-rec").addEventListener("click", () => {
  showRecInAlgo();
  document.getElementById("algo-state").textContent = `추천 받기 입력으로 돌아왔습니다 · 추천 점수 ${rec.last.total}점`;
});
document.getElementById("verify-control-card").addEventListener("click", (event) => {
  const button = event.target.closest("[data-verify]");
  if (button && !button.disabled) runVerify(button.dataset.verify);
});
document.getElementById("basic-choices").addEventListener("click", (event) => {
  const button = event.target.closest("[data-basic]");
  if (button && !button.disabled) runBasic(button.dataset.basic);
});

start();
