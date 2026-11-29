"use strict";

const FILE_SPECS = {
  "ai.csv": ["ai_id", "service", "plan", "model", "measure_type", "unit", "short_limit", "short_left", "short_reset", "long_limit", "long_left", "long_reset"],
  "result_assign.csv": ["작업명", "배정AI", "배분단위", "배분후세션잔여", "배분후주간잔여"],
  "result_unassigned.csv": ["작업명", "남은단위", "이유"],
  "result_tasks.csv": ["작업명", "과목", "유형", "단위수", "가치", "마감", "마감임박"],
  "result_quota.csv": ["ai_id", "배분전세션잔여", "배분후세션잔여", "배분전주간잔여", "배분후주간잔여"],
  "result_verify.csv": ["테스트번호", "그리디결과", "마감무시결과", "완전탐색결과", "그리디달성률", "마감무시달성률"],
  "result_summary.csv": ["항목", "값"]
};
const FILE_NAMES = Object.keys(FILE_SPECS);
const REASONS = ["마감 지남", "가능한 AI 없음", "소모량 알 수 없음", "한도 부족"];
const EMPTY_HINT = "CSV 파일을 불러오세요";
const loaded = new Map();
let ignored = [];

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

async function loadFiles(fileList) {
  ignored = [];
  for (const file of Array.from(fileList)) {
    const name = file.name.toLowerCase();
    if (!FILE_SPECS[name]) {
      ignored.push(file.name);
      continue;
    }
    try {
      const parsed = parseCSV(await file.text());
      const missing = FILE_SPECS[name].filter((col) => !parsed.header.includes(col));
      if (missing.length) loaded.set(name, { error: `열 없음: ${missing.join(", ")}` });
      else loaded.set(name, { records: parsed.records });
    } catch (err) {
      loaded.set(name, { error: "읽을 수 없음" });
    }
  }
  renderAll();
}

function records(name) {
  const entry = loaded.get(name);
  return entry && entry.records ? entry.records : null;
}

function missingMessage(names) {
  if (!loaded.size) return EMPTY_HINT;
  const parts = names.filter((n) => !records(n)).map((n) => {
    const entry = loaded.get(n);
    return entry && entry.error ? `${n} 형식 오류 (${entry.error})` : `${n} 없음`;
  });
  return parts.join(", ");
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

function summaryMap() {
  const rows = records("result_summary.csv");
  if (!rows) return null;
  return new Map(rows.map((r) => [r["항목"], r["값"]]));
}

function aiMap() {
  const rows = records("ai.csv");
  return new Map(rows ? rows.map((r) => [r.ai_id, r]) : []);
}

function leftText(aiId, side, value) {
  if (value !== "-1") return value;
  const ai = aiMap().get(aiId);
  if (!ai) return "한도 없음/알 수 없음";
  return ai[`${side}_limit`] === "-1" ? "한도 없음" : "알 수 없음";
}

function renderFileState() {
  const status = document.getElementById("file-status");
  const present = FILE_NAMES.filter((n) => records(n));
  const absent = FILE_NAMES.filter((n) => !records(n));
  for (const dd of document.querySelectorAll("[data-file-state]")) {
    const name = dd.dataset.fileState;
    if (!dd.dataset.label) dd.dataset.label = dd.textContent;
    const rows = records(name);
    const entry = loaded.get(name);
    if (rows) dd.textContent = `${dd.dataset.label} · ${rows.length}행`;
    else if (loaded.size) {
      dd.replaceChildren(document.createTextNode(`${dd.dataset.label} · `), el("span", "file-missing", entry && entry.error ? "형식 오류" : "없음"));
    }
  }
  if (!loaded.size) return;
  let text = `불러온 파일 ${present.length}/${FILE_NAMES.length}`;
  if (absent.length) text += ` · 없음: ${absent.join(", ")}`;
  if (ignored.length) text += ` · 무시한 파일: ${ignored.join(", ")}`;
  status.textContent = text;
}

function quotaBlock(dd, limit, before, after, hasQuota) {
  dd.replaceChildren();
  if (limit === "-1") {
    dd.append(unknownSpan("한도 없음"));
    return;
  }
  if (limit === "-2") {
    dd.append(unknownSpan("처리 불가"));
    return;
  }
  const max = Number(limit);
  const lines = [["배분 전", before], ["배분 후", hasQuota ? after : null]];
  for (const [label, value] of lines) {
    const line = el("div", "quota-line");
    line.append(el("span", "", label));
    if (value === null) {
      line.append(unknownSpan("result_quota.csv 없음"));
      dd.append(line);
      continue;
    }
    if (value === "-1" || value === undefined || value === "") {
      line.append(unknownSpan(limit === undefined ? "한도 없음/알 수 없음" : "알 수 없음"));
      dd.append(line);
      continue;
    }
    line.append(el("span", "", limit === undefined ? value : `${value} / ${limit}`));
    dd.append(line);
    if (Number.isFinite(max) && max > 0) {
      const meter = document.createElement("meter");
      meter.min = 0;
      meter.max = max;
      meter.value = Math.max(0, Math.min(max, Number(value)));
      meter.setAttribute("aria-label", `${label} 잔여 ${value} / ${limit}`);
      dd.append(meter);
    }
  }
}

function resetText(limit, reset) {
  if (limit === "-1") return unknownSpan("한도 없음");
  if (!reset || reset === "-1") return unknownSpan();
  return document.createTextNode(reset);
}

function renderStatus() {
  const box = document.getElementById("status-content");
  const empty = box.querySelector(".status-empty");
  const ais = records("ai.csv");
  const quotas = records("result_quota.csv");
  for (const card of box.querySelectorAll(".ai-card")) card.remove();
  if (!ais && !quotas) {
    empty.hidden = false;
    empty.querySelector("p").textContent = missingMessage(["ai.csv", "result_quota.csv"]);
    return;
  }
  empty.hidden = true;
  const quotaById = new Map(quotas ? quotas.map((q) => [q.ai_id, q]) : []);
  const source = ais || quotas;
  const template = document.getElementById("ai-card-template");
  for (const item of source) {
    const node = template.content.firstElementChild.cloneNode(true);
    const field = (name) => node.querySelector(`[data-field="${name}"]`);
    const ai = ais ? item : null;
    const quota = quotaById.get(item.ai_id) || null;
    field("title").textContent = ai ? `${ai.service} ${ai.plan}`.trim() : item.ai_id;
    field("model").textContent = ai ? `${ai.model} · ${ai.ai_id}` : "ai.csv 없음";
    if (ai) field("measure").textContent = `${ai.measure_type} (${ai.unit})`;
    else field("measure").replaceChildren(unknownSpan("ai.csv 없음"));
    quotaBlock(field("short"), ai ? ai.short_limit : undefined,
      quota ? quota["배분전세션잔여"] : ai.short_left, quota ? quota["배분후세션잔여"] : null, !!quota);
    quotaBlock(field("long"), ai ? ai.long_limit : undefined,
      quota ? quota["배분전주간잔여"] : ai.long_left, quota ? quota["배분후주간잔여"] : null, !!quota);
    if (ai) {
      field("shortReset").replaceChildren(resetText(ai.short_limit, ai.short_reset));
      field("longReset").replaceChildren(resetText(ai.long_limit, ai.long_reset));
      const times = [];
      if (ai.short_limit !== "-1" && ai.short_reset && ai.short_reset !== "-1") times.push(ai.short_reset);
      if (ai.long_limit !== "-1" && ai.long_reset && ai.long_reset !== "-1") times.push(ai.long_reset);
      times.sort();
      field("nextReset").replaceChildren(times.length ? document.createTextNode(times[0]) : unknownSpan());
    } else {
      for (const name of ["shortReset", "longReset", "nextReset"]) field(name).replaceChildren(unknownSpan("ai.csv 없음"));
    }
    box.append(node);
  }
}

function renderTasks() {
  const parts = cardParts(document.getElementById("tasks-card"));
  const rows = records("result_tasks.csv");
  if (!rows) return showEmpty(parts, missingMessage(["result_tasks.csv"]));
  if (!rows.length) return showEmpty(parts, "작업 없음");
  fillTable(parts, rows, (r) => {
    const urgent = r["마감임박"] === "예";
    return row([r["작업명"], r["과목"], r["유형"], r["단위수"], r["가치"], r["마감"],
      urgent ? el("span", "flag", "마감 임박") : el("span", "flag-quiet", "아니오")], urgent);
  });
}

function renderAssign() {
  const parts = cardParts(document.getElementById("assign-card"));
  const summary = summaryMap();
  if (summary) {
    fillMetrics(parts.metrics, [
      ["총가치", summary.get("총가치") || "항목 없음"],
      ["배분 작업 수", summary.get("배분 작업 수") || "항목 없음"],
      ["미처리 작업 수", summary.get("미처리 작업 수") || "항목 없음"],
      ["사용 AI 수", summary.get("사용 AI 수") || "항목 없음"]
    ]);
  } else {
    parts.metrics.hidden = true;
  }
  const rows = records("result_assign.csv");
  if (!rows) showEmpty(parts, missingMessage(summary ? ["result_assign.csv"] : ["result_assign.csv", "result_summary.csv"]));
  else if (!rows.length) showEmpty(parts, "배분된 작업 없음");
  else {
    fillTable(parts, rows, (r) => row([r["작업명"], r["배정AI"], r["배분단위"],
      leftText(r["배정AI"], "short", r["배분후세션잔여"]), leftText(r["배정AI"], "long", r["배분후주간잔여"])]));
    if (!summary) {
      parts.empty.hidden = false;
      parts.message.textContent = missingMessage(["result_summary.csv"]) + " (총가치 표시 불가)";
    }
  }
  const quotaParts = cardParts(document.getElementById("quota-card"));
  const quotas = records("result_quota.csv");
  if (!quotas) showEmpty(quotaParts, missingMessage(["result_quota.csv"]));
  else {
    fillTable(quotaParts, quotas, (q) => row([q.ai_id,
      leftText(q.ai_id, "short", q["배분전세션잔여"]), leftText(q.ai_id, "short", q["배분후세션잔여"]),
      leftText(q.ai_id, "long", q["배분전주간잔여"]), leftText(q.ai_id, "long", q["배분후주간잔여"])]));
  }
}

function renderUnassigned() {
  const parts = cardParts(document.getElementById("unassigned-card"));
  const rows = records("result_unassigned.csv");
  if (!rows) {
    parts.metrics.hidden = true;
    return showEmpty(parts, missingMessage(["result_unassigned.csv"]));
  }
  const counts = REASONS.map((reason) => [reason, `${rows.filter((r) => r["이유"] === reason).length}건`]);
  const other = rows.filter((r) => !REASONS.includes(r["이유"])).length;
  if (other) counts.push(["기타 이유", `${other}건`]);
  fillMetrics(parts.metrics, counts);
  if (!rows.length) return showEmpty(parts, "처리하지 못한 작업 없음");
  fillTable(parts, rows, (r) => row([r["작업명"], r["남은단위"], r["이유"]]));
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

function renderVerify() {
  const summary = summaryMap();
  const metricsParts = cardParts(document.getElementById("verify-metrics-card"));
  if (!summary) {
    metricsParts.metrics.hidden = true;
    showEmpty(metricsParts, missingMessage(["result_summary.csv"]));
  } else {
    const notRun = (key, fallbackKey) => summary.get(key) || summary.get(fallbackKey) || "항목 없음";
    const over = notRun("100% 초과 개수", "무작위 비교");
    const viol = notRun("기본 모드 위반 수", "무작위 비교");
    const counter = notRun("반례 결과", "반례");
    fillMetrics(metricsParts.metrics, [
      ["평균 달성률 (그리디)", notRun("무작위 평균 달성률(그리디)", "무작위 비교")],
      ["평균 달성률 (마감 무시)", notRun("무작위 평균 달성률(마감무시)", "무작위 비교")],
      ["100% 초과 개수", over, over !== "0" && over !== "미실행"],
      ["기본 모드 위반", viol, viol !== "0" && viol !== "미실행"],
      ["미달 원인: 마감 우선", notRun("미달 원인: 마감 우선", "무작위 비교")],
      ["미달 원인: 정수·순서", notRun("미달 원인: 정수·순서", "무작위 비교")],
      ["미달 원인: 기타", notRun("미달 원인: 기타", "무작위 비교")],
      ["동률 A", notRun("동률 A", "동률 테스트"), summary.get("동률 A") === "X"],
      ["동률 B", notRun("동률 B", "동률 테스트"), summary.get("동률 B") === "X"],
      ["반례 결과", counter.split(" (")[0], counter.startsWith("X")]
    ]);
    metricsParts.empty.hidden = true;
  }

  const summaryParts = cardParts(document.getElementById("summary-card"));
  const summaryRows = records("result_summary.csv");
  if (!summaryRows) showEmpty(summaryParts, missingMessage(["result_summary.csv"]));
  else fillTable(summaryParts, summaryRows, (r) => row([r["항목"], r["값"]]));

  const verifyParts = cardParts(document.getElementById("verify-card"));
  const verifyRows = records("result_verify.csv");
  if (!verifyRows) showEmpty(verifyParts, missingMessage(["result_verify.csv"]));
  else if (!verifyRows.length) showEmpty(verifyParts, "테스트 결과 없음");
  else {
    fillTable(verifyParts, verifyRows, (r) => row([r["테스트번호"], r["그리디결과"], r["마감무시결과"], r["완전탐색결과"],
      rateCell(r["그리디달성률"]), rateCell(r["마감무시달성률"])], isBelow(r["그리디달성률"]) || isBelow(r["마감무시달성률"])));
  }

  const counterCard = document.getElementById("counter-card");
  const counterParts = cardParts(counterCard);
  const counterBox = document.getElementById("counterexample");
  const counterText = summary ? summary.get("반례 설명") : null;
  if (!counterText) {
    counterBox.hidden = true;
    showEmpty(counterParts, summary ? (summary.get("반례") === "미실행" ? "반례 미실행 (메뉴 4에서 실행)" : "반례 설명 항목 없음") : missingMessage(["result_summary.csv"]));
  } else {
    const result = summary.get("반례 결과");
    counterBox.replaceChildren(el("p", "", counterText));
    if (result) counterBox.append(el("p", "", `결과: ${result}`));
    counterBox.hidden = false;
    counterParts.empty.hidden = true;
  }
}

function renderAll() {
  renderFileState();
  renderStatus();
  renderTasks();
  renderAssign();
  renderUnassigned();
  renderVerify();
}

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

const fileInput = document.getElementById("csv-files");

fileInput.addEventListener("change", async () => {
  if (fileInput.files.length) await loadFiles(fileInput.files);
  fileInput.value = "";
});

renderAll();
