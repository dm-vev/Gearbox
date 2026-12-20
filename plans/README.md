# Feature Specifications (`plans/`)

Этот каталог реализует **Spec-Driven Handover** (Google Multi-Agent Teamwork + Anthropic Planner/Generator split):

1. Перед написанием кода по любой фиче из `state/feature_list.json` агент-архитектор (`gearbox-architect`) создаёт файл `plans/<FEATURE_ID>-spec.md` на основе [TEMPLATE_SPEC.md](TEMPLATE_SPEC.md).
2. Инженер-реализатор (`gearbox-implementer`) работает строго в рамках этой спецификации и не меняет незаявленные файлы и контракты `abi/`.
3. Независимый верификатор (`gearbox-evaluator`) сверяет git diff, бюджеты памяти и прогон `./scripts/verify.sh --strict` именно против `plans/<FEATURE_ID>-spec.md`.
4. После слияния (merge) спецификация остаётся в репозитории как компактная архитектурная летопись принятых решений (ADR).
