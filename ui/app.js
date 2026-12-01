"use strict";

const DATA_FILES = ["ai.csv", "types.csv", "profiles.csv", "tasks.csv"];
const REASONS = ["마감 지남", "가능한 AI 없음", "소모량 알 수 없음", "한도 부족"];
const MAX_UNITS = 20;
const NAME_BYTES = 95;
const SUBJECT_BYTES = 47;
const MODE_TEXT = { max: "전부 최대치", demo: "데모 값", manual: "직접 입력" };
const MODE_NOTE = {
  max: "한도가 있는 쪽을 모두 최대치로, 재설정은 기준 시각 + 주기로 둡니다",
  demo: "발표용 데모 값입니다 (main.c의 DEMO_QUOTA). 재설정은 기준 시각 + 주기",
  manual: "칸을 직접 고치세요. 재설정을 비우면 기준 시각 + 주기"
};
const VERIFY_CARDS = { random: "verify-metrics-card", tie: "tie-card", counter: "counter-card", dp: "dp-card", time: "time-card", all: "verify-metrics-card" };
const reduceMotion = window.matchMedia("(prefers-reduced-motion: reduce)");
const VERIFY_NAMES = { random: "무작위 비교", tie: "동률 고정 테스트", counter: "반례", dp: "DP 비교", time: "실행 시간 측정" };

const state = {
  ai: [],
  types: [],
  profiles: [],
  exampleTasks: [],
  quotaMode: "max",
  quota: new Map(),
  tasks: [],
  urgent: new Map(),
  lastRun: null,
  stale: false,
  form: { type: null, value: null },
  busy: 0,
  compare: {}
};

const worker = new Worker("./worker.js");
const pending = new Map();
let callSeq = 0;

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

function engineCall(name, ...args) {
  return new Promise((resolve, reject) => {
    const id = ++callSeq;
    pending.set(id, { resolve, reject });
    worker.postMessage({ id, name, args });
  });
}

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

function el(tag, className, text) {
  const node = document.createElement(tag);
  if (className) node.className = className;
  if (text !== undefined) node.textContent = text;
  return node;
}

function unknownSpan(text) {
  return el("span", "unknown", text || "알 수 없음");
}

function cardParts(card) {
  return {
    table: card.querySelector(".table-scroll"),
    tbody: card.querySelector("tbody"),
    metrics: card.querySelector(".metrics"),
    empty: card.querySelector(".empty"),
    message: card.querySelector(".empty p")
  };
}

function showEmpty(parts, message) {
  if (parts.table) parts.table.hidden = true;
  parts.empty.hidden = false;
  parts.message.textContent = message;
}

function fillTable(parts, rows, buildRow) {
  parts.tbody.replaceChildren(...rows.map(buildRow));
  parts.table.hidden = false;
  parts.empty.hidden = true;
}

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

function urgentFlag(urgent) {
  return urgent ? el("span", "flag", "마감 임박") : el("span", "flag-quiet", "아니오");
}

function rateCell(text) {
  const value = parseFloat(text);
  if (Number.isFinite(value) && value < 100) return el("span", "flag", text);
  return document.createTextNode(text);
}

function isBelow(text) {
  const value = parseFloat(text);
  return Number.isFinite(value) && value < 100;
}

function pad(n) {
  return String(n).padStart(2, "0");
}

function inputTime(date) {
  return `${date.getFullYear()}-${pad(date.getMonth() + 1)}-${pad(date.getDate())}T${pad(date.getHours())}:${pad(date.getMinutes())}`;
}

function engineTime(value) {
  return /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}$/.test(value) ? value.replace("T", " ") : null;
}

function byteLength(text) {
  return new TextEncoder().encode(text).length;
}

function setStatus(text) {
  document.getElementById("engine-status").textContent = text;
}

function setFieldError(control, errorEl, message) {
  control.setAttribute("aria-invalid", message ? "true" : "false");
  errorEl.textContent = message || "";
}

const baseInput = document.getElementById("base-time");
const baseError = document.getElementById("base-time-error");
const runButton = document.getElementById("run-button");

function baseTime() {
  return engineTime(baseInput.value);
}

function checkBaseTime() {
  const ok = !!baseTime();
  setFieldError(baseInput, baseError, ok ? "" : "기준 시각을 날짜와 시각까지 입력하세요.");
  return ok;
}

function setBusy(delta) {
  state.busy += delta;
  const busy = state.busy > 0;
  runButton.disabled = busy || !state.ai.length;
  for (const id of ["scenario-demo", "scenario-max"]) document.getElementById(id).disabled = busy || !state.ai.length;
  for (const button of document.querySelectorAll("[data-verify], [data-basic]")) {
    button.disabled = busy || (button.dataset.basic && button.dataset.basic !== "example" && !state.lastRun);
  }
}

function markStale() {
  if (state.lastRun && !state.stale) {
    state.stale = true;
    setStatus("입력이 바뀌었습니다. 배분 실행을 다시 누르면 결과가 갱신됩니다.");
  }
  renderStateInfo();
}

function renderStateInfo() {
  document.getElementById("state-quota").textContent = MODE_TEXT[state.quotaMode];
  document.getElementById("state-tasks").textContent = `${state.tasks.length}개`;
  const run = document.getElementById("state-run");
  if (!state.lastRun) run.textContent = "실행 전";
  else run.textContent = `${state.lastRun.now} · 총가치 ${state.lastRun.total}${state.stale ? " (입력 바뀜)" : ""}`;
}

function quotaValue(ai, side, mode) {
  const limit = side === "s" ? ai.sLimit : ai.lLimit;
  if (limit < 0) return "";
  if (mode === "demo") return String(side === "s" ? ai.demoS : ai.demoL);
  return String(limit);
}

function setQuotaMode(mode) {
  state.quotaMode = mode;
  for (const ai of state.ai) {
    const q = state.quota.get(ai.id);
    if (mode !== "manual") {
      q.s = quotaValue(ai, "s", mode);
      q.l = quotaValue(ai, "l", mode);
      q.sr = "";
      q.lr = "";
    }
  }
  for (const button of document.querySelectorAll("[data-quota-mode]")) {
    button.setAttribute("aria-pressed", String(button.dataset.quotaMode === mode));
  }
  document.getElementById("quota-mode-note").textContent = MODE_NOTE[mode];
  renderStatus();
  markStale();
}

function checkQuotaLeft(ai, side, value) {
  const limit = side === "s" ? ai.sLimit : ai.lLimit;
  if (String(value).trim() === "") return "값을 입력하세요.";
  const v = Number(value);
  if (!Number.isFinite(v)) return "숫자를 입력하세요.";
  if (v < 0 || v > limit) return `0~${limit} 사이로 입력하세요.`;
  if (ai.measure === "B" && !Number.isInteger(v)) return "정수로 입력하세요.";
  return "";
}

function checkQuotaReset(value) {
  if (!value) return "";
  const t = engineTime(value);
  if (!t) return "날짜와 시각까지 입력하세요.";
  const base = baseTime();
  if (base && t <= base) return "기준 시각보다 뒤여야 합니다.";
  return "";
}

function quotaEditor(dd, ai, side, runQuota) {
  dd.replaceChildren();
  const limit = side === "s" ? ai.sLimit : ai.lLimit;
  const windowText = side === "s" ? ai.sWindow : ai.lWindow;
  if (limit < 0) {
    dd.append(unknownSpan("한도 없음"));
    return;
  }
  const q = state.quota.get(ai.id);
  const manual = state.quotaMode === "manual";
  const base = `q-${ai.id}-${side}`;

  const leftField = el("div", "field quota-field");
  const leftLabel = el("label", "", `잔여 (0~${limit}${ai.measure === "B" ? ", 정수" : ""})`);
  leftLabel.htmlFor = base;
  const leftRow = el("div", "quota-input-row");
  const leftInput = el("input");
  leftInput.type = "number";
  leftInput.id = base;
  leftInput.min = "0";
  leftInput.max = String(limit);
  leftInput.step = ai.measure === "B" ? "1" : "any";
  leftInput.inputMode = "decimal";
  leftInput.value = q[side];
  leftInput.disabled = !manual;
  const leftError = el("span", "field-error");
  leftError.id = `${base}-error`;
  leftError.setAttribute("aria-live", "polite");
  leftInput.setAttribute("aria-describedby", leftError.id);
  leftRow.append(leftInput, el("span", "unknown", `/ ${limit}`));
  const meter = document.createElement("meter");
  meter.min = 0;
  meter.max = limit;
  meter.value = Math.max(0, Math.min(limit, Number(q[side]) || 0));
  meter.setAttribute("aria-label", `${ai.id} ${side === "s" ? "세션" : "주간"} 잔여`);
  leftField.append(leftLabel, leftRow, meter, leftError);
  leftInput.addEventListener("input", () => {
    q[side] = leftInput.value;
    meter.value = Math.max(0, Math.min(limit, Number(leftInput.value) || 0));
    setFieldError(leftInput, leftError, checkQuotaLeft(ai, side, leftInput.value));
    markStale();
  });
  dd.append(leftField);

  if (runQuota) {
    const rq = runQuota.get(ai.id);
    const after = el("div", "quota-line");
    after.append(el("span", "", "배분 후"), el("span", "", `${side === "s" ? rq.sAfter : rq.lAfter} / ${limit}`));
    dd.append(after);
  }

  const resetField = el("div", "field quota-field");
  const resetLabel = el("label", "", `재설정 시각 (비우면 기준 시각 + ${windowText})`);
  resetLabel.htmlFor = `${base}r`;
  const resetInput = el("input");
  resetInput.type = "datetime-local";
  resetInput.id = `${base}r`;
  resetInput.value = q[`${side}r`];
  resetInput.disabled = !manual;
  const resetError = el("span", "field-error");
  resetError.id = `${base}r-error`;
  resetError.setAttribute("aria-live", "polite");
  resetInput.setAttribute("aria-describedby", resetError.id);
  resetInput.addEventListener("input", () => {
    q[`${side}r`] = resetInput.value;
    setFieldError(resetInput, resetError, checkQuotaReset(resetInput.value));
    markStale();
  });
  resetField.append(resetLabel, resetInput, resetError);
  dd.append(resetField);
}

function renderStatus() {
  const box = document.getElementById("status-content");
  const empty = box.querySelector(".status-empty");
  for (const card of box.querySelectorAll(".ai-card")) card.remove();
  if (!state.ai.length) {
    empty.hidden = false;
    return;
  }
  empty.hidden = true;
  const runQuota = state.lastRun && !state.stale ? new Map(state.lastRun.quota.map((q) => [q.id, q])) : null;
  const template = document.getElementById("ai-card-template");
  for (const ai of state.ai) {
    const node = template.content.firstElementChild.cloneNode(true);
    const field = (name) => node.querySelector(`[data-field="${name}"]`);
    field("title").textContent = `${ai.service} ${ai.plan}`.trim();
    field("model").textContent = `${ai.model} · ${ai.id}`;
    field("measure").textContent = `${ai.measure} (${ai.unit})`;
    quotaEditor(field("short"), ai, "s", runQuota);
    quotaEditor(field("long"), ai, "l", runQuota);
    if (runQuota) {
      const rq = runQuota.get(ai.id);
      const times = [rq.sReset, rq.lReset].filter((t) => t && t !== "-1").sort();
      field("nextReset").replaceChildren(times.length ? document.createTextNode(times[0]) : unknownSpan("없음"));
    } else {
      const windows = [ai.sLimit >= 0 ? ai.sWindow : null, ai.lLimit >= 0 ? ai.lWindow : null].filter(Boolean);
      field("nextReset").replaceChildren(windows.length ? document.createTextNode(`배분 실행 때 계산 (기준 시각 + ${windows.join(", ")})`) : unknownSpan("한도 없음"));
    }
    box.append(node);
  }
}

function typeInfo(code) {
  return state.types.find((t) => t.code === code) || { code, name: code, unit: "" };
}

function nextTaskId() {
  for (let k = 1; k < 1000; k++) {
    const id = `T${pad(k)}`;
    if (!state.tasks.some((t) => t.id === id)) return id;
  }
  return `T${Date.now()}`;
}

function renderTasks() {
  const parts = cardParts(document.getElementById("tasks-card"));
  if (!state.tasks.length) {
    showEmpty(parts, "작업이 없습니다. 예시 작업을 불러오거나 직접 추가하세요");
    return;
  }
  const known = state.lastRun && !state.stale;
  fillTable(parts, state.tasks, (t) => {
    const urgent = known ? state.urgent.get(t.id) : null;
    const remove = el("button", "choice-button row-button", "삭제");
    remove.type = "button";
    remove.setAttribute("aria-label", `${t.id} ${t.name} 삭제`);
    remove.addEventListener("click", () => {
      state.tasks = state.tasks.filter((x) => x !== t);
      document.getElementById("tasks-note").textContent = `${t.id}을(를) 삭제했습니다.`;
      renderTasks();
      markStale();
    });
    return row([t.id, t.name, t.subject, typeInfo(t.type).name, String(t.units), String(t.value), t.deadline,
      urgent === null || urgent === undefined ? el("span", "flag-quiet", "실행 전") : urgentFlag(urgent), remove], !!urgent);
  });
}

function exampleToTasks() {
  return state.exampleTasks.map((r) => ({
    id: r.task_id,
    name: r.name,
    subject: r.subject,
    type: r.type_code,
    units: r.units,
    value: r.value,
    deadline: r.deadline
  }));
}

function renderTypeChoices() {
  const box = document.getElementById("task-type");
  box.replaceChildren(...state.types.map((t) => {
    const button = el("button", "choice-button type-choice");
    button.type = "button";
    button.dataset.type = t.code;
    button.setAttribute("aria-pressed", "false");
    button.append(el("strong", "", t.name), el("small", "", t.unit));
    button.addEventListener("click", () => {
      state.form.type = t.code;
      for (const b of box.querySelectorAll("button")) b.setAttribute("aria-pressed", String(b === button));
      document.getElementById("task-units-hint").textContent = `1단위 = ${t.unit}`;
      setFieldError(box, document.getElementById("task-type-error"), "");
    });
    return button;
  }));
}

function renderValueChoices() {
  const box = document.getElementById("task-value");
  box.replaceChildren(...[1, 2, 3, 4, 5].map((v) => {
    const button = el("button", "choice-button value-choice", String(v));
    button.type = "button";
    button.setAttribute("aria-pressed", "false");
    button.addEventListener("click", () => {
      state.form.value = v;
      for (const b of box.querySelectorAll("button")) b.setAttribute("aria-pressed", String(b === button));
      setFieldError(box, document.getElementById("task-value-error"), "");
    });
    return button;
  }));
}

function setTaskDefaults(force) {
  const units = document.getElementById("task-units");
  const deadline = document.getElementById("task-deadline");
  if (force || units.value === "") units.value = "1";
  if (force) delete deadline.dataset.touched;
  if (baseTime() && !deadline.dataset.touched) {
    const next = new Date(baseInput.value);
    next.setDate(next.getDate() + 1);
    deadline.value = inputTime(next);
  }
}

function resetTaskForm() {
  document.getElementById("task-form").reset();
  setTaskDefaults(true);
  state.form.type = null;
  state.form.value = null;
  for (const b of document.querySelectorAll("#task-type button, #task-value button")) b.setAttribute("aria-pressed", "false");
  document.getElementById("task-units-hint").textContent = "";
}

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
  const base = baseTime();
  const checks = [
    [nameInput, "task-name-error", !name ? "작업명을 입력하세요." : byteLength(name) > NAME_BYTES ? `너무 깁니다 (최대 ${NAME_BYTES}바이트, 한글 1자 = 3바이트).` : ""],
    [subjectInput, "task-subject-error", !subject ? "과목을 입력하세요." : byteLength(subject) > SUBJECT_BYTES ? `너무 깁니다 (최대 ${SUBJECT_BYTES}바이트, 한글 1자 = 3바이트).` : ""],
    [document.getElementById("task-type"), "task-type-error", state.form.type ? "" : "유형을 고르세요."],
    [unitsInput, "task-units-error", unitsInput.value === "" ? "단위 수를 입력하세요." : !Number.isInteger(units) || units < 1 || units > MAX_UNITS ? `1~${MAX_UNITS} 사이 정수로 입력하세요.` : ""],
    [document.getElementById("task-value"), "task-value-error", state.form.value ? "" : "중요도를 고르세요."],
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
  const task = { id: nextTaskId(), name, subject, type: state.form.type, units, value: state.form.value, deadline };
  state.tasks.push(task);
  document.getElementById("tasks-note").textContent = `${task.id} ${task.name}을(를) 추가했습니다.`;
  resetTaskForm();
  renderTasks();
  markStale();
}

function renderCompare() {
  const box = document.getElementById("scenario-compare");
  const labels = [["demo", "시연 시나리오 (데모 값)"], ["max", "최대치 비교 (전부 최대치)"]].filter(([key]) => state.compare[key]);
  if (!labels.length) {
    box.hidden = true;
    return;
  }
  box.replaceChildren(el("p", "table-note", "시연 버튼으로 실행한 결과 비교 (기준 시각·예시 작업 같음, 잔여량만 다름)"),
    simpleTable("시나리오 비교", ["시나리오", "기준 시각", "총가치", "배분 작업 수", "미처리 작업 수", "사용 AI 수", "사용 AI"],
      labels.map(([key, name]) => {
        const c = state.compare[key];
        return row([name, c.now, c.total, String(c.assigned), String(c.unassigned), String(c.aiUsed), c.ais.join(", ")]);
      })));
  box.hidden = false;
}

async function runScenario(mode) {
  baseInput.value = "2026-12-01T14:00";
  checkBaseTime();
  state.tasks = exampleToTasks();
  document.getElementById("tasks-note").textContent = `예시 작업 ${state.tasks.length}개를 불러왔습니다.`;
  setQuotaMode(mode);
  setTaskDefaults(false);
  renderTasks();
  await runAllocation(mode);
}

function renderRun() {
  const r = state.lastRun;
  const summaryParts = cardParts(document.getElementById("run-summary-card"));
  fillMetrics(summaryParts.metrics, [
    ["총가치", r.total],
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
    r.order.forEach((o, i) => {
      const detailId = `step-${o.no}`;
      const toggle = el("button", "row-toggle");
      toggle.type = "button";
      toggle.setAttribute("aria-expanded", "false");
      toggle.setAttribute("aria-controls", detailId);
      toggle.setAttribute("aria-label", `${o.no}번째 선택 설명 펼치기`);
      toggle.append(el("span", "row-toggle-mark", "▸"), document.createTextNode(String(o.no)));
      const tr = row([toggle, `${o.id} ${o.name}`, urgentFlag(o.urgent), o.ratio, o.eff, o.ai, o.units], o.urgent);
      tr.classList.add("step-row");
      const detail = el("tr", "step-detail");
      detail.id = detailId;
      detail.hidden = true;
      const td = el("td");
      td.colSpan = 7;
      td.append(el("pre", "explain-text", r.steps[i] || "설명 없음"));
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
  else fillTable(assignParts, r.assign, (a) => row([`${a.id} ${a.name}`, a.ai, a.units, a.sAfter, a.lAfter]));

  const quotaParts = cardParts(document.getElementById("quota-card"));
  fillTable(quotaParts, r.quota, (q) => row([q.id, q.sBefore, q.sAfter, q.lBefore, q.lAfter, q.used ? "O" : ""]));

  renderCompare();

  const unParts = cardParts(document.getElementById("unassigned-card"));
  const counts = REASONS.map((reason) => [reason, `${r.unassigned.filter((u) => u.reason === reason).length}건`]);
  fillMetrics(unParts.metrics, counts);
  if (!r.unassigned.length) showEmpty(unParts, "처리하지 못한 작업 없음");
  else fillTable(unParts, r.unassigned, (u) => row([`${u.id} ${u.name}`, u.left, u.reason], true));
}

function clearServerErrors() {
  for (const node of document.querySelectorAll("#status-content .field-error")) node.textContent = "";
  for (const node of document.querySelectorAll("#status-content [aria-invalid]")) node.setAttribute("aria-invalid", "false");
}

function applyServerErrors(errors) {
  const taskMessages = [];
  let firstTab = null;
  for (const e of errors) {
    if (e.scope === "now") {
      setFieldError(baseInput, baseError, e.message);
    } else if (e.scope === "ai") {
      const input = document.getElementById(`q-${e.id}-${e.field}`);
      const err = document.getElementById(`q-${e.id}-${e.field}-error`);
      if (input && err) setFieldError(input, err, e.message);
      firstTab = firstTab || "tab-status";
    } else {
      taskMessages.push(`${e.id} ${e.field}: ${e.message}`);
      firstTab = firstTab || "tab-tasks";
    }
  }
  if (taskMessages.length) document.getElementById("tasks-note").textContent = taskMessages.join(" / ");
  if (firstTab) selectTab(document.getElementById(firstTab));
}

function quotaPayload() {
  return state.ai.map((ai) => {
    const q = state.quota.get(ai.id);
    return {
      id: ai.id,
      s: ai.sLimit >= 0 ? Number(q.s) : null,
      l: ai.lLimit >= 0 ? Number(q.l) : null,
      sr: engineTime(q.sr) || "",
      lr: engineTime(q.lr) || ""
    };
  });
}

function checkAllQuota() {
  let ok = true;
  for (const ai of state.ai) {
    const q = state.quota.get(ai.id);
    for (const side of ["s", "l"]) {
      const limit = side === "s" ? ai.sLimit : ai.lLimit;
      if (limit < 0) continue;
      const leftMsg = checkQuotaLeft(ai, side, q[side]);
      const resetMsg = checkQuotaReset(q[`${side}r`]);
      const base = `q-${ai.id}-${side}`;
      const input = document.getElementById(base);
      if (input) setFieldError(input, document.getElementById(`${base}-error`), leftMsg);
      const reset = document.getElementById(`${base}r`);
      if (reset) setFieldError(reset, document.getElementById(`${base}r-error`), resetMsg);
      if (leftMsg || resetMsg) ok = false;
    }
  }
  return ok;
}

async function runAllocation(label) {
  clearServerErrors();
  if (!checkBaseTime()) {
    baseInput.focus();
    return;
  }
  if (!checkAllQuota()) {
    setStatus("잔여량 입력을 확인하세요.");
    selectTab(document.getElementById("tab-status"));
    return;
  }
  if (!state.tasks.length) {
    setStatus("작업이 없습니다. 작업 목록에서 예시 작업을 불러오거나 직접 추가하세요.");
    selectTab(document.getElementById("tab-tasks"));
    return;
  }
  const tasks = state.tasks.map((t) => ({ id: t.id, name: t.name, subject: t.subject, type: t.type, units: String(t.units), value: String(t.value), deadline: t.deadline }));
  setBusy(1);
  setStatus("C 그리디(현실 모드)로 배분하는 중입니다...");
  try {
    const r = await engineCall("web_run", baseTime(), JSON.stringify(quotaPayload()), JSON.stringify(tasks));
    if (!r.ok) {
      setStatus(r.message || "입력을 확인하세요.");
      if (r.errors) applyServerErrors(r.errors);
      return;
    }
    state.lastRun = r;
    if (label) {
      state.compare[label] = {
        now: r.now,
        total: r.total,
        assigned: r.assignedTasks,
        unassigned: r.unassignedTasks,
        aiUsed: r.aiUsed,
        ais: r.quota.filter((q) => q.used).map((q) => q.id)
      };
    }
    state.stale = false;
    state.urgent = new Map(r.tasks.map((t) => [t.id, t.urgent]));
    setStatus(`배분 완료 (기준 시각 ${r.now}): 총가치 ${r.total}, 처리하지 못한 작업 ${r.unassignedTasks}개`);
    renderRun();
    renderStatus();
    renderTasks();
    renderStateInfo();
    selectTab(document.getElementById("tab-assign"));
  } catch (err) {
    setStatus(`엔진 오류: ${err.message}`);
  } finally {
    setBusy(-1);
  }
}

function showLog(text) {
  const pre = document.getElementById("log-text");
  const parts = cardParts(document.getElementById("log-card"));
  pre.textContent = text;
  pre.hidden = !text;
  parts.empty.hidden = !!text;
}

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
  fillTable(cardParts(document.getElementById("verify-card")), d.rows, (r) =>
    row([String(r.no), r.greedy, r.ignore, r.best, rateCell(r.rate), rateCell(r.rateIgnore), r.cause], r.below));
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

function renderTie(rows) {
  fillTable(cardParts(document.getElementById("tie-card")), rows, (r) =>
    row([r.case, r.desc, r.ratio, r.load, r.expect, r.got, r.ok ? "O" : el("span", "flag", "X")], !r.ok));
}

function renderCounter(d) {
  const box = document.getElementById("counterexample");
  box.replaceChildren(el("p", "", d.text), el("p", "", `기대 결과와 ${d.ok ? "일치 (O)" : "불일치 (X)"}`));
  box.hidden = false;
  fillTable(cardParts(document.getElementById("counter-card")), d.rows, (r) =>
    row([r.mode, r.first, r.firstValue, r.second, r.secondValue, r.total, String(r.missed)], r.missed > 0));
}

function renderDp(d) {
  const parts = cardParts(document.getElementById("dp-card"));
  fillMetrics(parts.metrics, [
    ["분할 ≥ DP ≥ 정수 위반", `${d.violations} / ${d.tests}`, d.violations > 0],
    ["정수 그리디/DP 평균", d.avg],
    ["정수 그리디/DP 최소", d.min],
    ["DP와 같은 개수", `${d.equal} / ${d.tests}`]
  ]);
  document.getElementById("dp-formula").hidden = false;
  fillTable(parts, d.rows, (r) => row([String(r.no), String(r.n), String(r.W), r.frac, r.dp, r.intGreedy, rateCell(r.rate), r.ok ? "O" : el("span", "flag", "X")], !r.ok || isBelow(r.rate)));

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

function renderTime(rows) {
  fillTable(cardParts(document.getElementById("time-card")), rows, (r) =>
    row([String(r.n), r.greedy, r.dp, r.timeout ? el("span", "flag", r.brute) : r.brute, rateCell(r.rate)], r.timeout));
}

async function runVerify(part) {
  const parts = part === "all" ? ["random", "tie", "counter", "dp"] : [part];
  const stateEl = document.getElementById("verify-state");
  const logs = [];
  const started = performance.now();
  setBusy(1);
  try {
    for (let i = 0; i < parts.length; i++) {
      const p = parts[i];
      stateEl.textContent = `실행 중: ${VERIFY_NAMES[p]}${parts.length > 1 ? ` (${i + 1}/${parts.length})` : ""}...`;
      const r = await engineCall("web_verify", p);
      if (!r.ok) throw new Error(r.message);
      if (r.log) logs.push(r.log);
      if (p === "random") renderRandom(r.random);
      else if (p === "tie") renderTie(r.tie);
      else if (p === "counter") renderCounter(r.counter);
      else if (p === "dp") renderDp(r.dp);
      else if (p === "time") renderTime(r.time);
    }
    stateEl.textContent = `완료: ${parts.map((p) => VERIFY_NAMES[p]).join(", ")} (${((performance.now() - started) / 1000).toFixed(1)}초)`;
    const target = document.getElementById(VERIFY_CARDS[part]);
    if (target) target.scrollIntoView({ behavior: reduceMotion.matches ? "auto" : "smooth", block: "start" });
  } catch (err) {
    stateEl.textContent = `오류: ${err.message}`;
  } finally {
    showLog(logs.join("\n"));
    setBusy(-1);
  }
}

function renderBasicChoices() {
  const box = document.getElementById("basic-choices");
  for (const button of box.querySelectorAll("[data-basic]:not([data-basic='example'])")) button.remove();
  for (const ai of state.ai) {
    const button = el("button", "choice-button", ai.id);
    button.type = "button";
    button.dataset.basic = ai.id;
    box.append(button);
  }
  setBusy(0);
}

async function runBasic(arg) {
  const card = document.getElementById("basic-card");
  const parts = cardParts(card);
  const note = document.getElementById("basic-note");
  const excluded = document.getElementById("basic-excluded");
  setBusy(1);
  try {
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
      : `마지막 배분 실행(${state.lastRun ? state.lastRun.now : ""})의 잔여량과 작업 기준. 효율 = 중요도 / 단위당 소모`;
    fillMetrics(parts.metrics, [["AI", r.ai], ["자원", r.side], ["총가치", r.total], ["사용 자원", r.used]]);
    if (!r.order.length) showEmpty(parts, "대상 작업 없음");
    else fillTable(parts, r.order, (o) => row([String(o.rank), `${o.id} ${o.name}`, String(o.units), o.value, o.cost, o.eff, o.amount, o.gain, o.rest, o.note], o.note !== "전부"));
    if (r.excluded.length) {
      excluded.replaceChildren(el("p", "table-note", "대상에서 빠진 작업"),
        simpleTable("대상에서 빠진 작업", ["작업", "이유"], r.excluded.map((x) => row([`${x.id} ${x.name}`, x.reason]))));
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

function renderFileState(counts) {
  for (const dd of document.querySelectorAll("[data-file-state]")) {
    const name = dd.dataset.fileState;
    if (!dd.dataset.label) dd.dataset.label = dd.textContent;
    if (counts[name] === undefined) dd.replaceChildren(document.createTextNode(`${dd.dataset.label} · `), el("span", "file-missing", "없음"));
    else dd.textContent = `${dd.dataset.label} · ${counts[name]}행`;
  }
}

async function start() {
  baseInput.value = inputTime(new Date());
  setTaskDefaults(true);
  renderValueChoices();
  renderStateInfo();
  let texts;
  try {
    texts = await Promise.all(DATA_FILES.map(async (name) => {
      const res = await fetch(`./data/${name}`);
      if (!res.ok) throw new Error(`${name} (${res.status})`);
      return res.text();
    }));
  } catch (err) {
    setStatus(`고정 데이터를 불러오지 못했습니다: ${err.message}`);
    renderFileState({});
    return;
  }
  const [aiCsv, typesCsv, profilesCsv, tasksCsv] = texts;
  let load;
  try {
    load = await engineCall("web_load", aiCsv, typesCsv, profilesCsv);
  } catch (err) {
    setStatus(`엔진 오류: ${err.message}`);
    return;
  }
  if (!load.ok) {
    setStatus(`${load.message} ${load.log || ""}`);
    return;
  }
  state.ai = load.ai;
  state.types = load.types;
  state.profiles = load.profiles;
  state.exampleTasks = parseCSV(tasksCsv).records;
  for (const ai of state.ai) state.quota.set(ai.id, { s: "", l: "", sr: "", lr: "" });
  renderFileState({ "ai.csv": state.ai.length, "types.csv": state.types.length, "profiles.csv": state.profiles.length, "tasks.csv": state.exampleTasks.length });
  renderTypeChoices();
  renderBasicChoices();
  setQuotaMode("max");
  renderTasks();
  setStatus(`엔진 준비 완료: AI ${state.ai.length}개, 유형 ${state.types.length}개, 프로필 ${state.profiles.length}개 (경고 ${load.warnings}건). 잔여량과 작업을 넣고 배분 실행을 누르세요.`);
  setBusy(0);
}

baseInput.addEventListener("input", () => {
  checkBaseTime();
  setTaskDefaults(false);
  markStale();
});
runButton.addEventListener("click", () => runAllocation());
document.getElementById("scenario-demo").addEventListener("click", () => runScenario("demo"));
document.getElementById("scenario-max").addEventListener("click", () => runScenario("max"));
document.getElementById("task-deadline").addEventListener("input", (event) => {
  event.target.dataset.touched = "1";
});
for (const button of document.querySelectorAll("[data-quota-mode]")) {
  button.addEventListener("click", () => setQuotaMode(button.dataset.quotaMode));
}
document.getElementById("task-form").addEventListener("submit", submitTask);
document.getElementById("load-example").addEventListener("click", () => {
  if (state.tasks.length && !window.confirm(`지금 작업 ${state.tasks.length}개를 지우고 예시 작업으로 바꿀까요?`)) return;
  state.tasks = exampleToTasks();
  document.getElementById("tasks-note").textContent = `예시 작업 ${state.tasks.length}개를 불러왔습니다.`;
  renderTasks();
  markStale();
});
document.getElementById("clear-tasks").addEventListener("click", () => {
  if (!state.tasks.length) return;
  if (!window.confirm(`작업 ${state.tasks.length}개를 전부 지울까요?`)) return;
  state.tasks = [];
  document.getElementById("tasks-note").textContent = "작업을 모두 지웠습니다.";
  renderTasks();
  markStale();
});
document.getElementById("verify-control-card").addEventListener("click", (event) => {
  const button = event.target.closest("[data-verify]");
  if (button && !button.disabled) runVerify(button.dataset.verify);
});
document.getElementById("basic-choices").addEventListener("click", (event) => {
  const button = event.target.closest("[data-basic]");
  if (button && !button.disabled) runBasic(button.dataset.basic);
});

const tabList = document.querySelector('[role="tablist"]');
const tabs = Array.from(tabList.querySelectorAll('[role="tab"]'));
const compactMenu = window.matchMedia("(max-width: 54rem)");

function syncTabOrientation() {
  tabList.setAttribute("aria-orientation", compactMenu.matches ? "horizontal" : "vertical");
}

syncTabOrientation();
compactMenu.addEventListener("change", syncTabOrientation);

function selectTab(selected) {
  for (const tab of tabs) {
    const active = tab === selected;
    tab.setAttribute("aria-selected", String(active));
    tab.tabIndex = active ? 0 : -1;
    document.getElementById(tab.getAttribute("aria-controls")).hidden = !active;
  }
  selected.focus();
}

tabList.addEventListener("click", (event) => {
  const tab = event.target.closest('[role="tab"]');
  if (tab) selectTab(tab);
});

tabList.addEventListener("keydown", (event) => {
  const current = tabs.indexOf(event.target);
  if (current < 0) return;

  let next;
  switch (event.key) {
    case "ArrowDown":
      if (compactMenu.matches) return;
      next = (current + 1) % tabs.length;
      break;
    case "ArrowUp":
      if (compactMenu.matches) return;
      next = (current - 1 + tabs.length) % tabs.length;
      break;
    case "ArrowRight": next = (current + 1) % tabs.length; break;
    case "ArrowLeft": next = (current - 1 + tabs.length) % tabs.length; break;
    case "Home": next = 0; break;
    case "End": next = tabs.length - 1; break;
    default: return;
  }
  event.preventDefault();
  selectTab(tabs[next]);
});

start();
