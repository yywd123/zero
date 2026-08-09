from __future__ import annotations

import argparse

import common
import config


def register_cli_argparser(subcommands) -> None:
    parser = subcommands.add_parser("plan", help="show a resolved Scaffold plan")
    parser.add_argument("transaction", choices=("build", "check", "image", "debug", "release"))
    parser.add_argument("profile")


def run(argument: argparse.Namespace) -> int:
    try:
        if argument.transaction == "build":
            config.build_profile(argument.profile)
            nodes = [{"id": f"build:{argument.profile}", "kind": "build", "depends_on": []}]
        elif argument.transaction == "check":
            check_profile = config.check_profile(argument.profile)
            targets = check_profile["targets"]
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
                nodes.append({"id": node_id, "kind": step["kind"], "depends_on": previous})
                previous = [node_id]
        else:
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
