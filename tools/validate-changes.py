"""Validate the worktree using the project's development build metadata."""

import concurrent.futures
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCES = {".c", ".C", ".cc", ".cpp", ".cxx", ".c++"}
HEADERS = {".h", ".H", ".hh", ".hpp", ".hxx", ".h++", ".ipp", ".inl", ".tpp"}


def capture(*args):
    return os.fsdecode(subprocess.check_output(args))


def run(*args, success=(0,)):
    try:
        return subprocess.run(args).returncode in success
    except FileNotFoundError:
        print(f"error: {args[0]} is required for this check", file=sys.stderr)
        return False


def changed_files():
    # With rename detection disabled, only the added destination survives the filter.
    diff = ("git", "diff", "--name-only", "-z", "--no-renames", "--diff-filter=ACMRTUXB")
    untracked = capture("git", "ls-files", "--others", "--exclude-standard", "-z")
    names = capture(*diff, "--cached") + capture(*diff) + untracked
    files = {
        Path(name)
        for name in names.split("\0")
        if name and Path(name).is_file() and not Path(name).is_symlink()
    }
    return files, sorted(files & {Path(name) for name in untracked.split("\0") if name})


def affected_units(build, sources, headers):
    database = build / "compile_commands.json"
    if not database.is_file():
        raise ValueError(f"{database} is missing. Run just configure to prepare the development build.")

    root = Path.cwd()
    compiled = set()
    objects = {}
    for entry in json.loads(database.read_text()):
        directory = Path(entry["directory"])
        source = Path(os.path.abspath(directory / entry["file"]))
        if source.is_relative_to(root) and source.suffix in SOURCES and source.is_file():
            compiled.add(source)
            objects[Path(os.path.abspath(directory / entry["output"]))] = source

    units = sources & compiled
    covered_headers = set()
    if headers:
        header_names = {os.path.relpath(header, build): header for header in headers}
        header_names.update({str(header): header for header in headers})
        # Ninja records direct and transitive includes per object. Restrict the
        # result to current compilation database entries and existing sources.
        source = None
        for line in capture("ninja", "-C", str(build), "-t", "deps").split("\n"):
            if line.startswith("    "):
                header = header_names.get(line[4:])
                if source is not None and header is not None:
                    units.add(source)
                    covered_headers.add(header)
            else:
                output, separator, _ = line.partition(": #deps ")
                source = objects.get(Path(os.path.abspath(build / output))) if separator else None

    for path in sorted(sources - compiled):
        print(f"error: {str(path.relative_to(root))!r} has no compilation database entry. "
              "Refresh the development configuration and check that its target is enabled.", file=sys.stderr)
    for path in sorted(headers - covered_headers):
        print(f"error: {str(path.relative_to(root))!r} has no recorded translation unit. "
              "Build its affected target to refresh Ninja's include dependencies.", file=sys.stderr)
    return sorted(units), sources <= compiled and headers <= covered_headers


def header_filter(headers, build):
    # Clang can report absolute or build-relative paths. Escape only POSIX ERE
    # metacharacters, preserving spaces and other literal filename characters.
    names = set()
    for header in headers:
        relative = os.path.relpath(header, build)
        names.update((str(header), relative, str(build / relative)))
    escaped = ["".join("\\" + char if char in r"\.^$[](){}*+?|" else char for char in name)
               for name in sorted(names)]
    return "^(" + "|".join(escaped) + ")$" if escaped else "^$"


def run_clang_tidy_parallel(base_args, units, jobs, export_dir=None):
    def invoke(item):
        index, unit = item
        command = [*base_args]
        if export_dir is not None:
            command.extend(("--export-fixes", str(export_dir / f"fixes-{index}.yaml")))
        command.append(str(unit))
        return subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

    try:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as executor:
            results = list(executor.map(invoke, enumerate(units)))
    except FileNotFoundError:
        print(f"error: {base_args[0]} is required for this check", file=sys.stderr)
        return False

    success = True
    for result in results:
        if result.returncode != 0:
            success = False
        if result.stdout and (export_dir is None or result.returncode != 0):
            sys.stdout.write(result.stdout)
            sys.stdout.flush()
    return success


def validate_cpp(build, sources, headers):
    files = sorted(sources | headers)
    print(f"Formatting {len(files)} changed C/C++ file(s)", flush=True)
    formatted = run("just", "_check_formatter") and run("clang-format", "-i", "--", *files)

    try:
        units, covered = affected_units(build, sources, headers)
    except (OSError, subprocess.CalledProcessError, ValueError, KeyError) as error:
        print(f"error: cannot select translation units: {error}", file=sys.stderr)
        return False

    if not units:
        return False
    jobs = min(len(units), os.cpu_count() or 1)
    tests = sum(unit.is_relative_to(Path.cwd() / "tests") for unit in units)
    print(f"Checking {len(units)} translation unit(s) with clang-tidy "
          f"({len(units) - tests} production, {tests} test, {jobs} jobs)", flush=True)
    tidy = ("clang-tidy", "-quiet", "-p", str(build), "--warnings-as-errors=*",
            f"--header-filter={header_filter(headers, build)}")
    # Export per unit without racing on shared headers. With no exports this
    # strict result is final, including failures that produced no fix file.
    with tempfile.TemporaryDirectory(prefix="nythera-validate-fixes-") as fix_dir:
        strict = run_clang_tidy_parallel(tidy, units, jobs, export_dir=Path(fix_dir))
        if not any(p.stat().st_size for p in Path(fix_dir).glob("*.yaml")):
            return formatted and covered and strict

        print("Applying exported fixes and rechecking all affected units", flush=True)
        applied = run("clang-apply-replacements", "--ignore-insert-conflict",
                      "--format", "--style=file", fix_dir)
    strict = run_clang_tidy_parallel(tidy, units, jobs)
    return formatted and covered and applied and strict


def main():
    build = Path(sys.argv[1]).absolute()
    files, untracked = changed_files()
    sources = {file.absolute() for file in files if file.suffix in SOURCES}
    headers = {file.absolute() for file in files if file.suffix in HEADERS}
    scripts = sorted(file.absolute() for file in files if file.suffix == ".sh")

    results = []
    if sources or headers:
        results.append(validate_cpp(build, sources, headers))
    if scripts:
        results.append(run("shellcheck", "--", *scripts))

    results.append(run("git", "diff", "--check"))
    results.append(run("git", "diff", "--cached", "--check"))
    for file in untracked:
        # A clean no-index diff can return 1 because the new file differs from /dev/null.
        results.append(run("git", "diff", "--no-index", "--check", "--", "/dev/null", file.absolute(), success=(0, 1)))
    return 0 if all(results) else 1


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, subprocess.CalledProcessError) as error:
        sys.exit(f"error: {error}")
