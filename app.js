"use strict";

// 결과 영역의 초기 빈 상태는 index.html에 있다.
function loadFiles() {
  // 추후 선택한 FileList에서 파일을 읽고 파일명에 맞는 영역에 연결한다.
}

function parseCSV() {
  // 추후 CSV 텍스트를 열 이름에 따라 파싱한다.
}

function renderStatus() {
  // ai.csv를 ai-card-template에 연결한다. -1은 unknown 요소로 표시한다.
  // 재설정 시각의 형식은 YYYY-MM-DD HH:mm이다.
}

function renderTasks() {
  // tasks.csv를 연결할 표와 마감 임박 여부를 표시할 열이 준비되어 있다.
}

function renderAssign() {
  // result_assign.csv를 연결할 표와 배분 전/후 비교 영역이 준비되어 있다.
}

function renderUnassigned() {
  // result_unassigned.csv의 이유는 한도 부족 / 가능한 AI 없음 / 소모량 알 수 없음이다.
}

function renderPlans() {
  // result_plans.csv를 연결할 추천 조합 카드와 전체 조합 비교표가 준비되어 있다.
}

function renderVerify() {
  // result_verify.csv를 연결할 요약, 결과표, 반례 설명 영역이 준비되어 있다.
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
const fileStatus = document.getElementById("file-status");
const fileHint = fileStatus.textContent;

fileInput.addEventListener("change", () => {
  const names = Array.from(fileInput.files, (file) => file.name);
  fileStatus.textContent = names.length ? names.join(", ") : fileHint;
  loadFiles();
});
