#!/usr/bin/env python3
"""Generate user-facing Markdown patch notes on an independent changelog branch."""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import pathlib
import random
import re
import subprocess
import sys
import time
import urllib.error
import urllib.request
from typing import Any

DEFAULT_MODELS = {
    "openai": "gpt-4o-mini",
    "anthropic": "claude-haiku-4-5",
    "gemini": "gemini-2.5-flash",
}

SECTION_ORDER = ("New Features", "Improvements", "Fixes", "Other Changes")
MAX_BATCH_CHARS = 40000
GEMINI_LARGE_CONTEXT_BATCH_CHARS = 250000
STATE_FILENAME = ".changelog-state.json"
DEFERRED_EXIT_CODE = 2
MAX_TRANSIENT_RETRIES = 3
BASE_BACKOFF_SECONDS = 2.0
MAX_RETRY_AFTER_SECONDS = 60.0

SYSTEM_PROMPT = """You write concise, release-style user-facing patch notes for Nythera Files, a native Wayland file manager for Linux.

Given a git commit log, diff summary, and code diff since the previous documented snapshot, produce a JSON object summarizing ONLY the most meaningful user-facing changes.

Rules:
1. Audience & tone: Write from the user's perspective in clear, plain language. Avoid internal symbol names, file paths, class names, or developer jargon unless a user would see them in the UI.
2. Concision & consolidation: Prioritise changes users are most likely to notice or care about. Consolidate related work into broad feature-level entries rather than describing individual controls, settings, or implementation details. Prefer one concise sentence per bullet describing a feature area over enumerating every capability within it.
3. Target length: For large updates, aim for roughly 8-15 bullets total across all sections as a concision guideline—never a hard cap that drops genuinely significant features or fixes. For smaller updates, use fewer entries where appropriate and never pad to reach a target.
4. Fixes: Preserve significant user-facing fixes (such as crashes, broken interactions, window dragging/resizing issues, layout/truncation/sizing bugs, and transfer safety fixes) under "Fixes" rather than dropping them or folding them into "Improvements" or "New Features". Consolidate related fixes where appropriate, and omit minor tweaks unless materially significant. Do not force a "Fixes" section if no significant fixes exist.
5. Accuracy: Only state features, improvements, or fixes directly supported by the provided commits and diff. Never invent or infer unsupported behaviour.
6. Exclusions: Exclude regression tests, unit tests, internal refactoring, code formatting, comments, developer documentation, CI/workflow maintenance, and changes with no meaningful user-facing impact.
7. Packaging & dependencies: Include packaging or dependency changes ONLY when they directly affect end users at runtime (for example, new runtime requirements or user-visible desktop integration); exclude packaging setup or distribution metadata additions (such as AUR PKGBUILD/.SRCINFO).
8. Empty result: If there are NO user-facing changes, set "has_user_facing_changes" to false and "sections" to {}.
9. Headings: Use only these section keys when non-empty: "New Features", "Improvements", "Fixes", "Other Changes". Omit empty sections.

Output strictly valid JSON matching this schema:
{
  "has_user_facing_changes": boolean,
  "sections": {
    "New Features": ["string"],
    "Improvements": ["string"],
    "Fixes": ["string"],
    "Other Changes": ["string"]
  }
}"""

MAP_SYSTEM_PROMPT = """You extract concise, high-level user-facing release note candidates from one diff chunk of a larger Nythera Files update.

Rules:
1. Summarise at the feature or capability level in plain user-facing language; do NOT catalogue individual controls, settings, or implementation details.
2. Keep each bullet to one concise sentence. Omit tests, refactoring, formatting, developer docs, and CI work.
3. Preserve significant user-facing fixes (such as crashes, broken interactions, window dragging/resizing issues, layout/truncation/sizing bugs, and data/transfer safety fixes) in "Fixes" rather than dropping them or merging them into "Improvements".
4. Include packaging or dependency changes only when they affect end-user runtime dependencies or desktop integration; exclude packaging setup (such as AUR PKGBUILD/.SRCINFO).
5. Only state changes directly supported by the provided commits and diff. Never invent or infer unsupported behaviour.
6. If this chunk has NO significant user-facing changes, set "has_user_facing_changes" to false and "sections" to {}.
7. Use only these section keys when non-empty: "New Features", "Improvements", "Fixes", "Other Changes". Omit empty sections.

Output strictly valid JSON matching this schema:
{
  "has_user_facing_changes": boolean,
  "sections": {
    "New Features": ["string"],
    "Improvements": ["string"],
    "Fixes": ["string"],
    "Other Changes": ["string"]
  }
}"""

REDUCE_SYSTEM_PROMPT = """You consolidate partial user-facing release note summaries from multiple chunks of a single Nythera Files update into concise, release-style patch notes.

Rules:
1. Prioritise changes users are most likely to notice or care about, and merge overlapping or related items into broad feature-level bullets.
2. Treat roughly 8-15 bullets total across all sections as a concision guideline for large updates (fewer for smaller updates; never pad)—never drop genuinely significant features or fixes solely to fit the target count.
3. Preserve significant user-facing fixes under "Fixes" rather than discarding them or reclassifying them as "Improvements" or "New Features". Consolidate related fixes where appropriate, and do not force a "Fixes" section if none exist.
4. Keep each bullet to one concise sentence in plain language; do not enumerate individual controls, settings, or minor internal tweaks.
5. Preserve factual grounding in the provided summaries; do not invent or infer unsupported changes.
6. Use only these section keys when non-empty: "New Features", "Improvements", "Fixes", "Other Changes". Omit empty sections.
7. If there are NO user-facing changes across all chunks, set "has_user_facing_changes" to false and "sections" to {}.

Output strictly valid JSON matching this schema:
{
  "has_user_facing_changes": boolean,
  "sections": {
    "New Features": ["string"],
    "Improvements": ["string"],
    "Fixes": ["string"],
    "Other Changes": ["string"]
  }
}"""


class TransientApiError(RuntimeError):
    def __init__(self, message: str, retry_after: float | None = None) -> None:
        super().__init__(message)
        self.retry_after = retry_after


class QuotaExhaustedError(RuntimeError):
    pass


def log(message: str, *, err: bool = False) -> None:
    stream = sys.stderr if err else sys.stdout
    print(message, file=stream, flush=True)


def run_git(repo_dir: pathlib.Path, *args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", "-C", str(repo_dir), *args],
        text=True,
        capture_output=True,
        check=check,
    )


def resolve_commit_sha(repo_dir: pathlib.Path, ref: str) -> str | None:
    if not ref or re.fullmatch(r"0+", ref):
        return None
    res = run_git(repo_dir, "rev-parse", "--verify", f"{ref}^{{commit}}", check=False)
    if res.returncode != 0:
        return None
    return res.stdout.strip()


def is_ancestor(repo_dir: pathlib.Path, ancestor: str, descendant: str) -> bool:
    res = run_git(repo_dir, "merge-base", "--is-ancestor", ancestor, descendant, check=False)
    return res.returncode == 0


def load_state(state_path: pathlib.Path) -> dict[str, Any]:
    if not state_path.is_file():
        return {
            "last_documented_sha": "",
            "last_documented_pkgver": "",
            "skipped_pkgvers": [],
            "entries": [],
        }
    data = json.loads(state_path.read_text(encoding="utf-8"))
    if not isinstance(data, dict):
        return {
            "last_documented_sha": "",
            "last_documented_pkgver": "",
            "skipped_pkgvers": [],
            "entries": [],
        }
    data.setdefault("last_documented_sha", "")
    data.setdefault("last_documented_pkgver", "")
    data.setdefault("skipped_pkgvers", [])
    data.setdefault("entries", [])
    return data


def resolve_base_commit(
    source_dir: pathlib.Path,
    state: dict[str, Any],
    head_sha: str,
    before: str,
    initial_baseline: str,
) -> str | None:
    recorded = state.get("last_documented_sha") or ""
    if recorded:
        sha = resolve_commit_sha(source_dir, recorded)
        if sha and is_ancestor(source_dir, sha, head_sha):
            return sha

    if initial_baseline:
        sha = resolve_commit_sha(source_dir, initial_baseline)
        if not sha:
            raise ValueError(
                f"Configured initial baseline '{initial_baseline}' does not exist in source repository"
            )
        if not is_ancestor(source_dir, sha, head_sha):
            raise ValueError(
                f"Configured initial baseline '{initial_baseline}' is not an ancestor of {head_sha}"
            )
        return sha

    before_sha = resolve_commit_sha(source_dir, before)
    if before_sha and is_ancestor(source_dir, before_sha, head_sha):
        return before_sha

    parent = run_git(source_dir, "rev-parse", "--verify", f"{head_sha}^1", check=False)
    if parent.returncode == 0:
        return parent.stdout.strip()
    return None


def split_large_file_diff(file_diff: str, max_chars: int) -> list[str]:
    if len(file_diff) <= max_chars:
        return [file_diff]

    lines = file_diff.splitlines(keepends=True)
    header_lines: list[str] = []
    hunks: list[list[str]] = []
    current_hunk: list[str] = []

    for line in lines:
        if line.startswith("@@ "):
            if current_hunk:
                hunks.append(current_hunk)
            current_hunk = [line]
        elif not hunks and not current_hunk:
            header_lines.append(line)
        else:
            current_hunk.append(line)

    if current_hunk:
        hunks.append(current_hunk)

    header = "".join(header_lines)
    if not hunks:
        return [file_diff[i : i + max_chars] for i in range(0, len(file_diff), max_chars)]

    chunks: list[str] = []
    current = header
    for hunk in hunks:
        hunk_text = "".join(hunk)
        if len(header) + len(hunk_text) > max_chars:
            if current != header:
                chunks.append(current)
                current = header
            step = max(1000, max_chars - len(header))
            for i in range(0, len(hunk_text), step):
                chunks.append(header + hunk_text[i : i + step])
            continue

        if len(current) + len(hunk_text) > max_chars and current != header:
            chunks.append(current)
            current = header + hunk_text
        else:
            current += hunk_text

    if current != header:
        chunks.append(current)

    return chunks


def collect_diff_batches(
    source_dir: pathlib.Path,
    base: str | None,
    head_sha: str,
    max_batch_chars: int = MAX_BATCH_CHARS,
) -> tuple[str, str, list[str], int]:
    rev_range = f"{base}..{head_sha}" if base else head_sha
    commits = run_git(
        source_dir,
        "log",
        "--no-merges",
        "--format=%h %s%n%b---",
        rev_range,
    ).stdout.strip()

    if not commits:
        return "", "", [], 0

    path_filters = ["--", ".", ":!tests", ":!.github", ":!docs"]
    if base:
        diff_stat = run_git(source_dir, "diff", "--stat", base, head_sha).stdout.strip()
        changed_files = [
            f
            for f in run_git(source_dir, "diff", "--name-only", base, head_sha, *path_filters).stdout.splitlines()
            if f.strip()
        ]
    else:
        diff_stat = run_git(source_dir, "show", "--stat", "--format=", head_sha).stdout.strip()
        changed_files = [
            f
            for f in run_git(
                source_dir, "diff-tree", "--no-commit-id", "--name-only", "-r", head_sha, *path_filters
            ).stdout.splitlines()
            if f.strip()
        ]

    if not changed_files:
        return commits, diff_stat, [""], 0

    file_diffs: list[str] = []
    for path in changed_files:
        if base:
            fd = run_git(source_dir, "diff", "--unified=2", base, head_sha, "--", path).stdout
        else:
            fd = run_git(source_dir, "show", "--unified=2", "--format=", head_sha, "--", path).stdout
        if fd.strip():
            file_diffs.extend(split_large_file_diff(fd, max_batch_chars))

    if not file_diffs:
        return commits, diff_stat, [""], len(changed_files)

    batches: list[str] = []
    current_parts: list[str] = []
    current_len = 0
    for part in file_diffs:
        if current_parts and current_len + len(part) > max_batch_chars:
            batches.append("\n".join(current_parts))
            current_parts = [part]
            current_len = len(part)
        else:
            current_parts.append(part)
            current_len += len(part)

    if current_parts:
        batches.append("\n".join(current_parts))

    return commits, diff_stat, batches, len(changed_files)


def is_daily_or_hard_quota_error(status: int, body: str) -> bool:
    if status == 402:
        return True
    lowered = body.lower()
    if status in (400, 403, 429) and any(
        marker in lowered for marker in (
            "insufficient_credits",
            "insufficient credits",
            "out of credits",
            "credits exhausted",
            "credit balance is exhausted",
        )
    ):
        return True
    if status != 429:
        return False
    markers = (
        "perday",
        "per_day",
        "daily",
        "free_tier",
        "freetier",
        "insufficient_quota",
        "billing",
    )
    return any(marker in lowered for marker in markers)


def parse_retry_after(headers: Any) -> float | None:
    if headers is None:
        return None
    raw = headers.get("Retry-After")
    if not raw:
        return None
    try:
        val = float(raw)
        return max(0.0, min(val, MAX_RETRY_AFTER_SECONDS))
    except ValueError:
        return None


def http_post_json(url: str, headers: dict[str, str], payload: dict[str, Any]) -> dict[str, Any]:
    data = json.dumps(payload).encode("utf-8")
    req = urllib.request.Request(url, data=data, headers=headers, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=90) as resp:
            return json.loads(resp.read().decode("utf-8"))
    except urllib.error.HTTPError as exc:
        body = exc.read().decode("utf-8", errors="replace")
        if is_daily_or_hard_quota_error(exc.code, body):
            raise QuotaExhaustedError(f"AI provider quota exhausted (HTTP {exc.code}): {body}") from exc
        if exc.code in (408, 429, 500, 502, 503, 504):
            raise TransientApiError(
                f"AI API transient HTTP {exc.code}: {body}",
                retry_after=parse_retry_after(exc.headers),
            ) from exc
        raise RuntimeError(f"AI API request failed with HTTP {exc.code}: {body}") from exc
    except (urllib.error.URLError, TimeoutError, ConnectionError) as exc:
        raise TransientApiError(f"AI API network error: {exc}") from exc


def call_ai(
    provider: str,
    api_key: str,
    model: str,
    base_url: str,
    system_prompt: str,
    user_prompt: str,
) -> str:
    if provider == "openai":
        root = (base_url or "https://api.openai.com/v1").rstrip("/")
        url = f"{root}/chat/completions"
        headers = {
            "Authorization": f"Bearer {api_key}",
            "Content-Type": "application/json",
        }
        payload = {
            "model": model,
            "temperature": 0.2,
            "response_format": {"type": "json_object"},
            "messages": [
                {"role": "system", "content": system_prompt},
                {"role": "user", "content": user_prompt},
            ],
        }
        resp = http_post_json(url, headers, payload)
        try:
            content = resp["choices"][0]["message"]["content"]
        except (KeyError, IndexError, TypeError) as exc:
            raise ValueError("Malformed OpenAI response structure") from exc
        if not isinstance(content, str):
            raise ValueError("OpenAI response content is not a string")
        return content

    if provider == "anthropic":
        url = f"{base_url.rstrip('/')}/v1/messages" if base_url else "https://api.anthropic.com/v1/messages"
        headers = {
            "x-api-key": api_key,
            "anthropic-version": "2023-06-01",
            "Content-Type": "application/json",
        }
        payload = {
            "model": model,
            "max_tokens": 1500,
            "temperature": 0.2,
            "system": system_prompt,
            "messages": [{"role": "user", "content": user_prompt}],
        }
        resp = http_post_json(url, headers, payload)
        blocks = resp.get("content")
        if not isinstance(blocks, list) or not blocks:
            raise ValueError("Malformed Anthropic response structure")
        parts = [block.get("text", "") for block in blocks if isinstance(block, dict) and block.get("type") == "text"]
        if not parts:
            raise ValueError("Anthropic response contained no text blocks")
        return "\n".join(parts)

    root = base_url.rstrip("/") if base_url else "https://generativelanguage.googleapis.com/v1beta"
    url = f"{root}/models/{model}:generateContent"
    headers = {
        "x-goog-api-key": api_key,
        "Content-Type": "application/json",
    }
    payload = {
        "system_instruction": {"parts": [{"text": system_prompt}]},
        "contents": [{"role": "user", "parts": [{"text": user_prompt}]}],
        "generationConfig": {
            "temperature": 0.2,
            "responseMimeType": "application/json",
        },
    }
    resp = http_post_json(url, headers, payload)
    candidates = resp.get("candidates")
    if not isinstance(candidates, list) or not candidates:
        raise ValueError("Gemini returned no candidates")
    parts = candidates[0].get("content", {}).get("parts", [])
    if not isinstance(parts, list) or not parts:
        raise ValueError("Malformed Gemini candidate parts")
    return "\n".join(part.get("text", "") for part in parts if isinstance(part, dict) and "text" in part)


def parse_ai_json(raw: str) -> dict[str, Any]:
    cleaned = raw.strip()
    if cleaned.startswith("```"):
        cleaned = re.sub(r"^```(?:json)?\s*", "", cleaned)
        cleaned = re.sub(r"\s*```$", "", cleaned)
    data = json.loads(cleaned)
    if not isinstance(data, dict):
        raise ValueError("AI response must be a JSON object")
    if not isinstance(data.get("has_user_facing_changes"), bool):
        raise ValueError("AI response missing boolean 'has_user_facing_changes'")
    if data["has_user_facing_changes"] and not isinstance(data.get("sections"), dict):
        raise ValueError("AI response missing 'sections' object")
    return data


def call_ai_json_with_retry(
    provider: str,
    api_key: str,
    model: str,
    base_url: str,
    system_prompt: str,
    user_prompt: str,
    max_retries: int = MAX_TRANSIENT_RETRIES,
    base_backoff: float = BASE_BACKOFF_SECONDS,
) -> dict[str, Any]:
    last_error: Exception | None = None
    for attempt in range(max_retries + 1):
        try:
            raw = call_ai(provider, api_key, model, base_url, system_prompt, user_prompt)
            return parse_ai_json(raw)
        except QuotaExhaustedError:
            raise
        except (TransientApiError, json.JSONDecodeError, ValueError) as exc:
            last_error = exc
            if attempt >= max_retries:
                if isinstance(exc, TransientApiError) and "HTTP 429" in str(exc):
                    raise QuotaExhaustedError(f"Rate limit persisted after retries: {exc}") from exc
                raise
            delay = exc.retry_after if isinstance(exc, TransientApiError) and exc.retry_after is not None else (
                base_backoff * (2**attempt) + random.uniform(0.0, 0.5)
            )
            log(
                f"AI call failed ({type(exc).__name__}); retry {attempt + 1}/{max_retries} in {delay:.1f}s...",
                err=True,
            )
            time.sleep(delay)
    raise RuntimeError(f"AI call failed unexpectedly: {last_error}")


def format_sections(data: dict[str, Any]) -> str | None:
    if not data.get("has_user_facing_changes"):
        return None
    sections = data.get("sections")
    if not isinstance(sections, dict):
        return None

    ordered_keys = [k for k in SECTION_ORDER if k in sections]
    extra_keys = [k for k in sections if k not in SECTION_ORDER]

    blocks: list[str] = []
    for key in [*ordered_keys, *extra_keys]:
        items = sections.get(key)
        if not isinstance(items, list):
            continue
        cleaned_items = [str(item).strip() for item in items if str(item).strip()]
        if not cleaned_items:
            continue
        lines = [f"### {key}", ""]
        lines.extend(f"- {item}" for item in cleaned_items)
        blocks.append("\n".join(lines))

    if not blocks:
        return None
    return "\n\n".join(blocks) + "\n"


def render_entry_file(pkgver: str, date_str: str, body: str) -> str:
    return f"# {pkgver} ({date_str})\n\n{body.rstrip()}\n"


def render_changelog_readme(latest_entry: dict[str, str], latest_body: str, previous_entries: list[dict[str, str]]) -> str:
    lines = [
        "# Nythera Files — Testing Patch Notes",
        "",
        "User-facing changes for `nythera-files-git` testing snapshots.",
        "",
        f"## Latest Update: {latest_entry['pkgver']} ({latest_entry['date']})",
        "",
        latest_body.rstrip(),
    ]
    if previous_entries:
        lines.extend(
            [
                "",
                "---",
                "",
                "## Previous Updates",
                "",
            ]
        )
        for entry in previous_entries:
            lines.append(f"- [{entry['pkgver']}]({entry['path']}) — {entry['date']}")
    lines.append("")
    return "\n".join(lines)


def summarize_changes(
    provider: str,
    api_key: str,
    model: str,
    base_url: str,
    pkgver: str,
    base: str | None,
    commits: str,
    diff_stat: str,
    batches: list[str],
) -> dict[str, Any]:
    if len(batches) == 1:
        user_prompt = (
            f"Package version: {pkgver}\n"
            f"Commits since previous documented snapshot ({base or 'initial'}):\n"
            f"{commits}\n\n"
            f"Diff summary:\n{diff_stat or '(none)'}\n\n"
            f"Relevant code diff:\n{batches[0] or '(no user-facing source diff)'}\n"
        )
        log(f"Starting batch 1/1 (~{len(user_prompt):,} chars)...")
        t0 = time.monotonic()
        result = call_ai_json_with_retry(provider, api_key, model, base_url, SYSTEM_PROMPT, user_prompt)
        log(f"Completed batch 1/1 in {time.monotonic() - t0:.1f}s.")
        return result

    partial_summaries: list[dict[str, Any]] = []
    total = len(batches)
    for idx, batch in enumerate(batches, start=1):
        chunk_prompt = (
            f"Package version: {pkgver} (diff chunk {idx} of {total})\n"
            f"Commits since previous documented snapshot ({base or 'initial'}):\n"
            f"{commits}\n\n"
            f"Diff summary:\n{diff_stat if idx == 1 else '(see chunk 1)'}\n\n"
            f"Code diff chunk {idx}/{total}:\n{batch}\n"
        )
        log(f"Starting map batch {idx}/{total} (~{len(chunk_prompt):,} chars)...")
        t0 = time.monotonic()
        parsed = call_ai_json_with_retry(provider, api_key, model, base_url, MAP_SYSTEM_PROMPT, chunk_prompt)
        log(f"Completed map batch {idx}/{total} in {time.monotonic() - t0:.1f}s.")
        if parsed.get("has_user_facing_changes"):
            partial_summaries.append(parsed)

    if not partial_summaries:
        log("All map batches reported no user-facing changes; skipping reduce pass.")
        return {"has_user_facing_changes": False, "sections": {}}

    reduce_prompt = (
        f"Package version: {pkgver}\n"
        f"Consolidate these {len(partial_summaries)} partial patch-note summaries into one final JSON object:\n\n"
        f"{json.dumps(partial_summaries, indent=2)}\n"
    )
    log(
        f"Starting reduce pass for {len(partial_summaries)} batch summary/summaries "
        f"(~{len(reduce_prompt):,} chars)..."
    )
    t0 = time.monotonic()
    reduced = call_ai_json_with_retry(provider, api_key, model, base_url, REDUCE_SYSTEM_PROMPT, reduce_prompt)
    log(f"Completed reduce pass in {time.monotonic() - t0:.1f}s.")
    return reduced


def resolve_max_batch_chars(provider: str, model: str, override: str = "") -> int:
    raw = (override or os.environ.get("AI_MAX_BATCH_CHARS") or "").strip()
    if raw:
        val = int(raw)
        if val <= 0:
            raise ValueError("AI_MAX_BATCH_CHARS must be a positive integer")
        return val
    if provider == "gemini" or "gemini" in model.lower():
        return GEMINI_LARGE_CONTEXT_BATCH_CHARS
    return MAX_BATCH_CHARS


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-dir", default=".", help="Path to checked-out source repository")
    parser.add_argument("--changelog-dir", required=True, help="Path to checked-out changelog branch")
    parser.add_argument("--pkgver", required=True, help="Published AUR pkgver string")
    parser.add_argument("--head", default="HEAD", help="Current snapshot commit SHA")
    parser.add_argument("--before", default="", help="Previous testing ref SHA from push event")
    parser.add_argument("--initial-baseline", default="", help="Explicit baseline commit/tag for initial run")
    parser.add_argument("--draft-file", default="", help="Optional JSON draft cache to avoid regenerating on retry")
    parser.add_argument("--max-batch-chars", default="", help="Optional override for per-batch diff size limit")
    parser.add_argument("--date", default=dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d"))
    parser.add_argument("--dry-run", action="store_true", help="Inspect range and batches without calling AI")
    args = parser.parse_args()

    source_dir = pathlib.Path(args.source_dir)
    changelog_dir = pathlib.Path(args.changelog_dir)
    state_path = changelog_dir / STATE_FILENAME

    head_sha = resolve_commit_sha(source_dir, args.head)
    if not head_sha:
        raise ValueError(f"Could not resolve head commit '{args.head}'")

    state = load_state(state_path)
    entries: list[dict[str, str]] = state["entries"]
    skipped_pkgvers: list[str] = state["skipped_pkgvers"]

    year = args.date.split("-")[0]
    rel_entry_path = f"{year}/{args.pkgver}.md"
    entry_file = changelog_dir / rel_entry_path

    if (
        any(e.get("pkgver") == args.pkgver for e in entries)
        or args.pkgver in skipped_pkgvers
        or entry_file.exists()
    ):
        log(f"Snapshot {args.pkgver} is already recorded on changelog branch; skipping.")
        return 0

    base = resolve_base_commit(source_dir, state, head_sha, args.before, args.initial_baseline)
    if base and base == head_sha:
        log("Base commit matches HEAD; nothing new to summarize.")
        return 0

    range_label = f"{base[:12]}..{head_sha[:12]}" if base else f"initial..{head_sha[:12]}"
    log(f"Processing snapshot {args.pkgver} ({range_label})...")

    provider = (os.environ.get("AI_PROVIDER") or "openai").strip().lower()
    if provider not in DEFAULT_MODELS:
        raise ValueError(f"Unsupported AI_PROVIDER '{provider}'. Expected one of: {', '.join(DEFAULT_MODELS)}")

    model = (os.environ.get("AI_MODEL") or DEFAULT_MODELS[provider]).strip()
    max_batch_chars = resolve_max_batch_chars(provider, model, args.max_batch_chars)

    commits, diff_stat, batches, file_count = collect_diff_batches(
        source_dir, base, head_sha, max_batch_chars=max_batch_chars
    )
    if not commits:
        log("No commits found since previous documented snapshot; skipping.")
        return 0

    total_diff_chars = sum(len(b) for b in batches)
    total_input_chars = len(commits) + total_diff_chars
    log(
        f"Collected {file_count} relevant changed file(s); "
        f"approx input size ~{total_input_chars:,} chars (~{len(commits):,} commit log, ~{total_diff_chars:,} diff)."
    )
    log(
        f"Prepared {len(batches)} map batch(es) "
        f"(provider={provider}, model={model}, limit={max_batch_chars:,} chars/batch)."
    )

    if args.dry_run:
        log(f"Dry run batch sizes: {[len(b) for b in batches]}")
        return 0

    draft_path = pathlib.Path(args.draft_file) if args.draft_file else None
    parsed: dict[str, Any] | None = None
    if draft_path and draft_path.is_file():
        cached = json.loads(draft_path.read_text(encoding="utf-8"))
        if isinstance(cached, dict) and cached.get("pkgver") == args.pkgver and isinstance(cached.get("summary"), dict):
            log(f"Reusing cached patch notes draft for {args.pkgver}; skipping AI generation.")
            parsed = cached["summary"]

    if parsed is None:
        base_url = (os.environ.get("AI_BASE_URL") or "").strip()
        api_key = (os.environ.get("AI_API_KEY") or "").strip()
        if not api_key:
            raise RuntimeError("AI_API_KEY environment variable is required")

        try:
            parsed = summarize_changes(
                provider=provider,
                api_key=api_key,
                model=model,
                base_url=base_url,
                pkgver=args.pkgver,
                base=base,
                commits=commits,
                diff_stat=diff_stat,
                batches=batches,
            )
        except QuotaExhaustedError as exc:
            log(
                f"::warning::Deferring patch note generation for {args.pkgver} because the AI provider reported insufficient credits or a hard limit: {exc}",
                err=True,
            )
            return DEFERRED_EXIT_CODE

        if draft_path:
            draft_path.parent.mkdir(parents=True, exist_ok=True)
            draft_path.write_text(
                json.dumps({"pkgver": args.pkgver, "sha": head_sha, "summary": parsed}, indent=2) + "\n",
                encoding="utf-8",
            )
            log(f"Saved patch notes draft cache to {draft_path}.")

    body = format_sections(parsed)
    if not body:
        log(f"Final patch notes: no user-facing changes detected for {args.pkgver}.")
        state["last_documented_sha"] = head_sha
        state["last_documented_pkgver"] = args.pkgver
        state["skipped_pkgvers"] = [*skipped_pkgvers, args.pkgver]
        state_path.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")
        log(f"Updated {STATE_FILENAME} (recorded skipped non-user-facing snapshot).")
        return 0

    log(f"Final patch notes generated for {args.pkgver}.")
    entry_file.parent.mkdir(parents=True, exist_ok=True)
    entry_file.write_text(render_entry_file(args.pkgver, args.date, body), encoding="utf-8")

    new_entry = {
        "pkgver": args.pkgver,
        "date": args.date,
        "sha": head_sha,
        "path": rel_entry_path,
    }
    updated_entries = [new_entry, *entries]

    readme_text = render_changelog_readme(new_entry, body, entries)
    (changelog_dir / "README.md").write_text(readme_text, encoding="utf-8")

    state["last_documented_sha"] = head_sha
    state["last_documented_pkgver"] = args.pkgver
    state["entries"] = updated_entries
    state_path.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")

    log(f"Wrote {rel_entry_path}, updated README.md and {STATE_FILENAME} on changelog branch.")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as exc:
        print(f"::error::{exc}", file=sys.stderr)
        raise SystemExit(1)
