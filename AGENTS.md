# QSqlBuilder — agent instructions

## Read first
- `ROADMAP.md`: product scope and work order.
- `docs/architecture.md`: proposed direction, constraints and open decisions.
- The assigned GitHub issue, its linked dependencies, and the actual source/test files. Legacy source and README describe current behavior; architecture examples may be proposed.
- Never assume an issue is implemented because a plan exists.

## Project rules
- Preserve the small fluent Qt/C++ query builder. No ORM, mandatory table/entity registration, code generation, full SQL parser, new large dependencies, or unrequested rewrite.
- Prefer C++17 and compatibility with Qt 5.15 and Qt 6. Keep existing qmake project until a reviewed migration decision. Use Qt Core/Sql and idiomatic C++.
- Intended database targets: PostgreSQL, SQLite, Microsoft SQL Server/QODBC. MySQL is outside mandatory scope. Do not claim compatibility that has not been tested.
- Separate values (QVariant bindings), identifiers (structured, dialect-appropriate quoting) and explicitly trusted raw SQL. Never interpolate ordinary data values into SQL or repair final SQL using global string replacement. Do not log bound data or credentials by default.
- Respect QSqlDatabase connection ownership and thread affinity; never close/remove a borrowed connection. Avoid global state and accidental cross-thread connections.
- Preserve the original fluent syntax where practical, and document deliberately approved breaks. New API examples in architecture docs are proposals, not a requirement to use exactly those overloads.
- Keep existing MIT license and credits. Do not import code/assets with incompatible rights.

## Work on issues
1. Confirm dependencies and inspect current build/test status. If a dependency is missing, report it and stop rather than implementing unrelated architectural work.
2. One tightly scoped issue per branch/PR; do not push to master or merge/close issues without maintainer approval. If overlap is unavoidable, coordinate explicitly. Avoid unrelated formatting changes.
3. Add/adjust focused tests and provide exact commands, versions, pass/fail/skip results. Never claim tests ran when unavailable.
4. Unit tests should validate compiled SQL plus ordered typed bindings without a live external DB. Integration tests use only disposable or explicitly dedicated test databases; do not run the legacy hard-coded DB tests against real databases, use production credentials, modify unrelated DBs, or silently start destructive setup.
5. Explain public API changes, error paths, dialect limitations and decisions in PR. Link the issue; keep ROADMAP/architecture consistent if a decision changes. Do not close external issue #1 before genuine SQL Server verification.

## Agent tiers (recommendations)
- Codex: lifetime/ownership, prepared-query core, transactions, API design, tricky JOIN/expression changes and review.
- GLM: build/CI, bounded feature work, design spikes, dialect implementation with review; request Codex review for correctness-sensitive changes.
- Qwen + review: small mechanical fixes after decisions, data-driven tests such as #15, isolated documentation and examples #16, individual simple operators after #14 is split. Supply precise scope, existing patterns and acceptance tests. Do not let a small task expand into an architectural rewrite.
- A stronger model can review low-cost agent output; model choice never replaces tests. If unsure, report blockers rather than inventing API or behavior.

## Before marking work complete
- Acceptance criteria evaluated; tests and limitations reported.
- No secrets or private environments in repository, commits, examples or CI.
- Unrelated changes excluded; compatibility decisions captured.
- Maintainer reviews any release, tag, upstream registry submission, and destabilizing API change.