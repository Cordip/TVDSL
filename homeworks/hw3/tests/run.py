import os
from pathlib import Path
import subprocess
import sys


def invoke(binary, *args, stdout=subprocess.PIPE):
    return subprocess.run(
        [binary, *args],
        stdout=stdout,
        stderr=subprocess.PIPE,
        text=True,
        timeout=10,
        check=False,
    )


def require(condition, details):
    if not condition:
        raise AssertionError(details)


def check_example(binary, path, stage, messages, *, verbose=False):
    args = ("--verbose", str(path)) if verbose else (str(path),)
    result = invoke(binary, *args)
    context = f"{path}\n{result.stderr}\n{result.stdout[:1000]}"
    require(result.returncode == (0 if stage == "ok" else 1), context)
    require(bool(result.stdout) == (stage != "parse"), context)
    if stage != "parse" and verbose:
        require(result.stdout.startswith("Module @"), context)
        require('inferred="' in result.stdout, context)
    elif stage != "parse":
        require(" → " in result.stdout.splitlines()[0], context)
        require('inferred="' not in result.stdout and "[#" not in result.stdout, context)
    expected = [f"{path}:{message}" for message in messages]
    require(result.stderr.splitlines() == expected, (context, expected))
    return result.stdout


def expectations(path):
    cases = {}
    for line in path.read_text().splitlines():
        if not line or line.startswith("#"):
            continue
        if line.startswith("  "):
            messages.append(line.strip())
            continue
        name, stage = line.split()
        require(name not in cases and stage in {"ok", "parse", "semantic"}, line)
        messages = []
        cases[name] = stage, messages
    return cases


def main():
    binary = str(Path(sys.argv[1]).resolve())
    examples = Path(sys.argv[2])
    tests = Path(__file__).parent
    positive = tests / "positive"
    negative = tests / "negative"
    cases = expectations(tests / "examples.expected")
    actual = {str(path.relative_to(examples)) for path in examples.glob("*/*.funny")}
    require(actual == cases.keys(), (actual - cases.keys(), cases.keys() - actual))
    for name, (stage, messages) in cases.items():
        check_example(binary, examples / name, stage, messages)
        check_example(binary, examples / name, stage, messages, verbose=True)

    example = tests.parent / "example.funny"
    good = check_example(binary, example, "ok", [])
    require(good == (positive / "compact.tree").read_text(), good)
    detail = check_example(binary, example, "ok", [], verbose=True)
    require('Call name="count_and_copy" inferred="(int, int[])"' in detail, detail)

    positive_cases = {
        "int_arithmetic.funny": ("r = -(x + 1) * 2 / 3 - 4: int", 'Binary op="-" inferred="int"'),
        "typed_local.funny": ("└── tmp: int", 'Local name="tmp" type="int" inferred="int"'),
        "infer_local.funny": ("└── tmp: int", 'Local name="tmp" inferred="int"'),
        "array_copy.funny": ("r = a: int[]", 'Var name="a" inferred="int[]"'),
        "array_index.funny": ("r = a[i]: int", 'Index inferred="int"'),
        "array_update.funny": ("r[0] = 42: int  →  r: int[]", 'ArrayUpdate inferred="int[]"'),
        "array_length.funny": ("r = length(a): int", 'Call name="length" inferred="int"'),
        "function_call.funny": ("r = add(x, 1): int", 'Call name="add" inferred="int"'),
        "multiple_results.funny": (
            "n, b = pair(a): (int, int[])",
            'Call name="pair" inferred="(int, int[])"',
        ),
        "recursive_call.funny": (
            "r = countdown(n - 1): int",
            'Call name="countdown" inferred="int"',
        ),
        "conditional.funny": ("if n < 0: bool", 'condition: Compare op="<" inferred="bool"'),
        "logical_operators.funny": (
            "if not false and true or false -> true: bool",
            'condition: Logical op="->" inferred="bool"',
        ),
        "while_invariant.funny": (
            "while r < n: bool",
            'invariant: Compare op=">=" inferred="bool"',
        ),
        "contracts.funny": ("requires n >= 0: bool", 'Compare op=">" inferred="bool"'),
        "formula_call.funny": (
            "requires nonnegative(n): bool",
            'Call name="nonnegative" inferred="bool"',
        ),
        "quantifiers.funny": (
            "assert forall (i: int | exists (j: int | i <= j)): bool",
            'Quantifier op="forall" inferred="bool"',
        ),
        "assert.funny": ("assert n >= 0: bool", 'predicate: Compare op=">=" inferred="bool"'),
        "assume.funny": ("assume n >= 0: bool", 'predicate: Compare op=">=" inferred="bool"'),
    }
    for name, (compact_type, verbose_type) in positive_cases.items():
        source = positive / name
        tree = check_example(binary, source, "ok", [])
        require(compact_type in tree, (source, compact_type, tree))
        detail = check_example(binary, source, "ok", [], verbose=True)
        require(verbose_type in detail, (source, verbose_type, detail))

    negative_cases = {
        "bad_unknown_name.funny": "2:9: error: unknown variable 'missing'",
        "bad_duplicate_declaration.funny": (
            "1:49: error: duplicate declaration of variable 'tmp'"
        ),
        "bad_type_mismatch.funny": "2:9: error: assignment: expected int, found int[]",
        "bad_arg_count.funny": "6:9: error: function 'add': expected 2 arguments, found 1",
        "bad_inferred_type_conflict.funny": "3:11: error: assignment: expected int, found int[]",
        "bad_cannot_infer_local.funny": "1:46: error: cannot infer type of local 'tmp'",
    }
    for name, message in negative_cases.items():
        check_example(binary, negative / name, "semantic", [message])
        check_example(binary, negative / name, "semantic", [message], verbose=True)

    source = negative / "partial.funny"
    errors = [
        "2:13: error: type of local 'item' is unknown before assignment",
        "5:9: error: unknown variable 'missing'",
        "6:16: error: argument 1 of function 'length': expected int[], found int",
    ]
    partial = check_example(binary, source, "semantic", errors)
    require(partial == (negative / "partial.tree").read_text(), partial)
    detail = check_example(binary, source, "semantic", errors, verbose=True)
    require('Var name="item" inferred="?"' in detail, detail)

    for name, assignment in (
        ("good_precedence.funny", "r = 1 + 2 * 3 - 4: int"),
        ("good_parentheses.funny", "r = (1 + 2) * (3 - 4): int"),
    ):
        tree = check_example(binary, examples / "step01" / name, "ok", [])
        require(assignment in tree, tree)

    for args in ((), ("--verbose",), ("--unknown", str(example))):
        usage = invoke(binary, *args)
        require(usage.returncode == 2 and not usage.stdout and "Usage:" in usage.stderr, usage)
    missing = invoke(binary, str(tests / "missing.funny"))
    require(
        missing.returncode == 1 and not missing.stdout and "cannot read input" in missing.stderr,
        missing,
    )

    reader, writer = os.pipe()
    os.close(reader)
    with os.fdopen(writer, "wb") as output:
        broken = invoke(binary, str(example), stdout=output)
    require(broken.returncode == 1 and "cannot write standard output" in broken.stderr, broken)
    print(
        f"{len(cases)} course examples, {len(positive_cases)} local positive cases, "
        f"and {len(negative_cases) + 1} local negative cases "
        "passed in both modes, along with CLI checks"
    )


if __name__ == "__main__":
    main()
