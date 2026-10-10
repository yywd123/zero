#!/usr/bin/env python3
"""Kernel Closure Manifest 的唯一记录生产者；不覆盖 bundle 或全仓 identity。"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/scaffold'))
from license_compliance import _dependency_inputs, _normalized_dependency_path


def digest(value):
    return hashlib.sha256((json.dumps(value, sort_keys=True, separators=(',', ':'))+'\n').encode()).hexdigest()


def identity(path):
    p = Path(path)
    return dict(path=p.as_posix(), bytes=p.stat().st_size, sha256=hashlib.sha256(p.read_bytes()).hexdigest())


def tool_identity(command):
    path = shutil.which(command) if not Path(command).is_file() else command
    if not path:
        raise ValueError('tool unavailable: '+command)
    path = str(Path(path).resolve())
    result = subprocess.run([path, '--version'], text=True, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT)
    return dict(command=command, executable=identity(path),
                version=result.stdout.splitlines()[0] if result.stdout else None,
                version_exit_code=result.returncode)


def compiler_implementation(compiler):
    records = []
    if 'clang' in subprocess.check_output([compiler, '--version'], text=True).lower():
        # Clang frontend 在 driver executable 中；外部 assembler/linker 仍独立记录。
        records.append(tool_identity(compiler))
        names = ('as', 'ld')
    else:
        names = ('cc1', 'collect2', 'lto1', 'lto-wrapper', 'as', 'ld')
    for name in names:
        path = subprocess.check_output([compiler, '-print-prog-name='+name], text=True).strip()
        records.append(tool_identity(path))
    if 'cc1' in names:
        plugin = subprocess.check_output([compiler, '-print-file-name=liblto_plugin.so'], text=True).strip()
        if not Path(plugin).is_file():
            raise ValueError('compiler LTO plugin unavailable: '+plugin)
        records.append(dict(command='LTO linker plugin', executable=identity(str(Path(plugin).resolve())),
                            version_owner=tool_identity(compiler)['executable']))
    return records


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', required=True)
    parser.add_argument('--config', required=True)
    parser.add_argument('--elf', required=True)
    parser.add_argument('--efi', required=True)
    for name in ('sources', 'records', 'link-inputs', 'tools'):
        parser.add_argument('--'+name, nargs='+', required=True)
    args = parser.parse_args()
    root = Path.cwd()
    paths = set(args.sources)
    depfiles = {}
    for record in args.records:
        obj, source, dep = record.split('|')
        if dep in depfiles.setdefault((obj, source), set()):
            raise ValueError('duplicate Kernel depfile: '+record)
        depfiles[(obj, source)].add(dep)
        target, dependencies = _dependency_inputs(Path(dep))
        if target.strip() != obj or source not in dependencies:
            raise ValueError('Kernel depfile/source mismatch: '+record)
        paths.update(_normalized_dependency_path(root, item) for item in dependencies)
    for (obj, source), deps in depfiles.items():
        if source.endswith('.S') and deps != {obj[:-2]+'.d', obj+'.d'}:
            raise ValueError('Kernel assembly depfiles must be paired: '+source)
    generated = sorted(p for p in paths if p.startswith('output/'))
    source = sorted(paths-set(generated))
    producer_modules = sorted({str(Path(str(module.__file__)).resolve())
                               for module in sys.modules.values()
                               if getattr(module, '__file__', None)
                               and Path(str(module.__file__)).is_file()})
    record = dict(owner='Kernel', scope='actual-build-closure',
                  coverage='PARTIAL',
                  uncovered=['tool runtime shared-library closure',
                             'dynamic imports not executed by this producer',
                             'compiler subprocess execution not traced',
                             'non-compiler shell/build tools not covered',
                             'complete build execution not observed'],
                  artifacts={'symbols': identity(args.elf), 'efi': identity(args.efi)},
                  source_include=[identity(p) for p in source],
                  generated=[identity(p) for p in generated],
                  config=identity(args.config),
                  link=[identity(p) for p in sorted(args.link_inputs)],
                  producer={'interpreter': tool_identity(sys.executable),
                            'loaded_modules': [identity(p) for p in producer_modules]},
                  compiler_implementation=compiler_implementation(args.tools[0]),
                  tools=[tool_identity(t) for t in args.tools])
    record['identity'] = digest(record)
    Path(args.output).write_text(json.dumps(record, sort_keys=True, indent=2)+'\n')
    print('Kernel closure: '+record['identity'])


if __name__ == '__main__':
    main()
