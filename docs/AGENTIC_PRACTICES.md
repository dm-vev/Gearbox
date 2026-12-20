# Gearbox6 OS — Agentic Engineering Practices & Harness Guide

Этот документ объединяет проверенные инженерные практики **Anthropic** и **Google** в единую рабочую обвязку для распределённой разработки **Gearbox6 OS** (bare-metal C++20 микроядро для ESP32-S3 + Host-симулятор + self-hosted мост).

---

## 1. Синтез практик Anthropic + Google

| Принцип | Источник | Как реализовано в Gearbox6 |
|---|---|---|
| **Environment is Memory (внешняя память вместо раздутого контекста)** | Anthropic (*Effective Harnesses for Long-Running Agents*) | Структурированный `state/feature_list.json` + append-only `state/progress.log` + атомарные Git-коммиты. Новая сессия стартует с чистого контекста через `./scripts/init.sh`. |
| **Default-FAIL контракты** | Anthropic (*Harness Design for Long-Running App Dev*) | Каждая фича в `state/feature_list.json` рождается с `"passes": false`. Переключить в `true` можно только после `./scripts/verify.sh --strict` и вердикта независимого Evaluator'а. |
| **Разделение Planner → Generator → Evaluator** | Anthropic (GAN-like separation) + Google ADK (Evaluator-Reviewer Gate) | Генератор кода не имеет права сам себе ставить «зачёт». Независимый агент-Evaluator в чистом контексте проверяет diff, инварианты архитектуры и запускает тесты. |
| **Spec-Driven Handover** | Google (Multi-Agent Teamwork) | Архитектор фиксирует контракт и план в `plans/<feature-id>-spec.md` (с жёстким списком файлов владения и бюджетом SRAM/PSRAM). Инженер реализует строго по спецификации. |
| **Root `AGENTS.md` + Three-Tier Boundaries** | Google / Agentic AI Foundation (`AGENTS.md`) + Anthropic (`CLAUDE.md`) | Компактный `AGENTS.md` (команды верификации на самом верху, чёткие секции `ALWAYS / ASK FIRST / NEVER`, карта владения модулями) + тонкий `CLAUDE.md` без дублирования. |
| **Progressive Disclosure (навыки по требованию)** | Google Antigravity (`.agents/skills/`) | Вся процедурная логика ролей разложена по `.agents/skills/*/SKILL.md` и подгружается только в нужный момент, не засоряя контекстное окно. |
| **Детерминированные механические гейты и Lifecycle Hooks** | Google Antigravity (`.agents/hooks.json`) + Anthropic Guardrails | `./scripts/check_invariants.py` механически ловит нарушения bare-metal правил (`FreeRTOS`, `try/catch`, `RTTI`, пробой границы World0/World1); `.agents/hooks.json` страхует от опасных команд и забытой верификации. |
| **Распределённая параллельная разработка без конфликтов** | Google ADK (Graph Fan-Out / Gather) + Git Worktrees | Контракт-first заморозка заголовков в `abi/` → параллельные агенты в изолированных ветках через `./scripts/worktree.sh` → независимый Evaluator на каждый PR/ветку → последовательный merge с прогоном `./scripts/verify.sh`. |

---

## 2. Топология распределённой разработки (Multi-Agent Pipeline)

```text
                ┌──────────────────────────────┐
                │  1. ARCHITECT (Planner)      │
                │  Читает VISION + ARCH + JSON │
                │  Пишет plans/<id>-spec.md    │
                │  Замораживает abi/ контракты │
                └──────────────┬───────────────┘
                               │ (Contract Freeze)
          ┌────────────────────┼────────────────────┐
          ▼                    ▼                    ▼
┌──────────────────┐ ┌──────────────────┐ ┌──────────────────┐
│ 2a. IMPLEMENTER  │ │ 2b. IMPLEMENTER  │ │ 2c. IMPLEMENTER  │
│ worktree: kernel │ │ worktree: sim    │ │ worktree: bridge │
│ (только свои     │ │ (только свои     │ │ (только свои     │
│  файлы + тесты)  │ │  файлы + тесты)  │ │  файлы + тесты)  │
└────────┬─────────┘ └────────┬─────────┘ └────────┬─────────┘
         │ verify.sh          │ verify.sh          │ verify.sh
         ▼                    ▼                    ▼
┌────────────────────────────────────────────────────────────┐
│ 3. EVALUATOR (Свежий чистый контекст, read-only ревьюер)   │
│ • Проверяет diff против plans/<id>-spec.md и ARCHITECTURE  │
│ • Запускает ./scripts/verify.sh --strict (ASan/UBSan)      │
│ • Выдаёт вердикт PASS / FAIL с конкретными замечаниями     │
└─────────────────────────────┬──────────────────────────────┘
                              │ PASS → merge + update feature_list.json
                              ▼
┌────────────────────────────────────────────────────────────┐
│ 4. STATE COMMIT & CONTEXT RESET                            │
│ • Атомарный git commit                                     │
│ • Запись в state/progress.log                              │
│ • Жёсткий сброс контекста перед следующей фичей            │
└────────────────────────────────────────────────────────────┘
```

---

## 3. Жёсткие правила для предотвращения типовых сбоев агентов

1. **Против «context rot» и «context anxiety»:** не держи один чат на 5 фич подряд. Одна фича → один чистый цикл (или субагент в чистом контексте) → коммит → запись в `state/progress.log` → сброс.
2. **Против предвзятой самооценки (self-evaluation bias):** агент, написавший код, **никогда** не является финальным ревьюером. Evaluator запускается отдельным субагентом без истории генератора.
3. **Против конфликтов при параллельном кодинге:**
   - Параллельные агенты работают в разных `git worktree` (`.worktrees/<feature-id>`).
   - Ни два агента одновременно не редактируют один и тот же каталог (см. карту владения в `AGENTS.md`).
   - Любое изменение в `abi/` идёт **отдельной короткой задачей ДО** старта параллельного фан-аута.
4. **Против архитектурного дрейфа:** `./scripts/check_invariants.py` запускается на каждый `./scripts/verify.sh` и падает с ошибкой при попытке затащить `FreeRTOS`, `esp_elf`, `try/catch`, `RTTI`, `new`/`malloc` в критичных путях или нарушить границу `World0`/`World1`.
5. **Разделение по моделям:**
   - Ядро, HAL, компилятор/линкер, протоколы, тесты, интеграция: Antigravity / Claude / Gemini (в рамках этой обвязки).
   - UX-архитектура, визуальная дизайн-система и макеты (`design/`): Codex (`gpt-6.3-astra`) через навык `gearbox-codex-ui-handoff`.

---

## 4. Как запускать работу (Quickstart)

### Одиночный цикл (1 фича)
1. `./scripts/init.sh` — выбрать следующую разблокированную фичу (например, `M0-01`).
2. Активировать `gearbox-architect` → получить `plans/M0-01-spec.md`.
3. В чистой сессии / субагенте активировать `gearbox-implementer` → реализовать строго по спеке + прогнать `./scripts/verify.sh`.
4. В отдельном субагенте активировать `gearbox-evaluator` → аудит + `./scripts/verify.sh --strict` → при `PASS` обновить `state/feature_list.json` и `state/progress.log`.

### Параллельный спринт (несколько независимых модулей)
1. Заморозить интерфейсы в `abi/` и закоммитить в `main`.
2. Создать worktree под каждую фичу: `./scripts/worktree.sh create M1-01` и `./scripts/worktree.sh create M1-02`.
3. Запустить параллельных Implementer-субагентов (по одному на worktree) по навыку `gearbox-parallel-swarm`.
4. На каждую ветку прогнать независимого `gearbox-evaluator`, затем влить по очереди с контрольным `./scripts/verify.sh --strict`.
