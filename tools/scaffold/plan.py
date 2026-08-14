from __future__ import annotations

import argparse

import common
import config


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("plan", help="show a resolved Scaffold plan")
    parser.add_argument("transaction", choices=("build", "check", "image", "debug", "debug-matrix", "release"))
    parser.add_argument("profile")
    parser.add_argument("--filter", action="append", default=[], metavar="FACTOR=VALUES")


def run(argument: argparse.Namespace) -> int:
    try:
        if argument.transaction == "build":
            config.build_profile(argument.profile)
            nodes = [{"id": f"build:{argument.profile}", "kind": "build", "depends_on": []}]
        elif argument.transaction == "check":
            check_profile = config.check_profile(argument.profile)
            targets = check_profile["checks"]
            assert isinstance(targets, list)
            nodes = [
                {"id": f"check:{target[6:]}", "kind": "check", "depends_on": []}
                for target in targets
            ]
        elif argument.transaction == "image":
            image_profile = config.image_profile(argument.profile)
            build_name = str(image_profile["build"])
            config.build_profile(build_name)
            nodes = [
                {"id": f"build:{build_name}", "kind": "build", "depends_on": []},
                {"id": f"image:{argument.profile}", "kind": "image", "depends_on": [f"build:{build_name}"]},
            ]
        elif argument.transaction == "release":
            release_profile = config.release_profile(argument.profile)
            steps = release_profile["steps"]
            assert isinstance(steps, list)
            nodes = []
            previous: list[str] = []
            for step in steps:
                assert isinstance(step, dict)
                node_id = f"release:{step['id']}"
                node = {"id": node_id, "kind": step["kind"], "depends_on": previous}
                if step["kind"] == "matrix":
                    import matrix as matrix_runner
                    matrix = config.matrix_profile(str(step["target_profile"]))
                    node["profile"] = matrix["profile"]
                    node["instances"] = matrix_runner._instances(
                        matrix, list(step.get("filters", [])),
                    )
                nodes.append(node)
                previous = [node_id]
        elif argument.transaction == "debug-matrix":
            import matrix as matrix_runner
            matrix_profile = config.matrix_profile(argument.profile)
            debug_name = str(matrix_profile["profile"])
            debug_profile = config.debug_profile(debug_name)
            build_name = str(debug_profile.get("build", ""))
            nodes = ([{"id": f"build:{build_name}", "kind": "build", "depends_on": []}] if build_name else [])
            nodes.append({
                "id": f"matrix:{argument.profile}", "kind": "matrix",
                "depends_on": [f"build:{build_name}"] if build_name else [],
                "profile": debug_name,
                "instances": matrix_runner._instances(matrix_profile, list(getattr(argument, "filter", []))),
            })
        elif argument.transaction == "debug":
            debug_profile = config.debug_profile(argument.profile)
            build_name = str(debug_profile["build"])
            config.build_profile(build_name)
            nodes = [
                {"id": f"build:{build_name}", "kind": "build", "depends_on": []},
                {"id": f"debug:{argument.profile}", "kind": "debug", "depends_on": [f"build:{build_name}"]},
            ]
    except config.ConfigError as error:
        print(f"plan: {error}")
        return 1
    plan = {
        "schema": "scaffold.plan.v1",
        "transaction": argument.transaction,
        "profile": argument.profile,
        "nodes": nodes,
        "identity": common.value_identity(nodes),
    }
    plan_dir = common.REPO_ROOT / "output" / "scaffold-plans"
    plan_dir.mkdir(parents=True, exist_ok=True)
    common.write_json(plan_dir / f"{argument.transaction}-{argument.profile}.json", plan)
    print(common.canonical_json(plan).decode("utf-8"), end="")
    return 0


def _matrix_instances(matrix: dict[str, object]) -> list[dict[str, object]]:
    import itertools
    parameters = matrix["parameters"]
    assert isinstance(parameters, dict)
    names = list(parameters)
    values = []
    for name in names:
        spec = parameters[name]
        assert isinstance(spec, dict)
        values.append(spec["values"])
    return [dict(zip(names, combination)) for combination in itertools.product(*values)]
