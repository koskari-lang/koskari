# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
koskari.serialize.incremental

Compile .ki sources into .kio bodies, stamped from the source they were
compiled from; loading a .kio lives in koskari.module.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import importlib
import os
import sys
from contextlib import contextmanager
from warnings import warn

from ..lib import demand_call
from ..module import (
    compile_top_level, init_module, load_facets, new_module)
from ..reader import source_open, source_str
from .codex import KioFile, KioMeta


def compile_top_level_to_codes(mod, filename, source_stream):
    """
    Read top-level forms from a SourceStream and return compiled Code
    objects, running each as it is compiled so compile-time artifacts
    are available to the forms after it. Function code is placed and
    sealed as under a source load, so each record of it carries the
    placement the module's pragma chose

    :param mod: module namespace for evaluation side effects
    :param filename: logical source filename for the load facets
    :param source_stream: SourceStream from source_open or source_str
    :return: list of Code objects in source order
    """

    ns = vars(mod)
    bodies = []

    with load_facets(mod, filename, seal=True, detach=True) as facets:
        for code in compile_top_level(*facets, source_stream):
            bodies.append(code)
            demand_call(code.expression(ns))

    return bodies


async def compile_top_level_to_codes_async(mod, filename, source_stream):
    """
    Read top-level forms from a SourceStream and return compiled Code
    objects, awaiting each on the event loop as it is compiled, so a
    form may suspend. Otherwise as compile_top_level_to_codes

    :param mod: module namespace for evaluation side effects
    :param filename: logical source filename for the load facets
    :param source_stream: SourceStream from source_open or source_str
    :return: list of Code objects in source order
    """

    ns = vars(mod)
    bodies = []

    with load_facets(mod, filename, seal=True, detach=True) as facets:
        for code in compile_top_level(*facets, source_stream):
            bodies.append(code)
            await code.expression(ns)()

    return bodies


# the name a .kio build runs under when the file's own name would run
# a body guarded by __name__ or names no module at all
SYNTHETIC_MODULE_NAME = '__kio_compile__'


def _is_package_dir(directory):
    return (os.path.isfile(os.path.join(directory, '__init__.ki'))
            or os.path.isfile(os.path.join(directory, '__init__.py')))


def module_identity(ki_path):
    """
    The dotted module name and parent package name an import of ki_path
    would give it, and the directory an import would search: every
    directory above the file that holds an __init__.ki or __init__.py
    is a package segment, and an __init__ file names the package
    itself. A file under no package is named by its stem alone, unless
    that stem is __main__, which would run a body guarded by __name__
    at build; it gets the synthetic name instead

    :param ki_path: path to the source file
    :return: (name, package, directory) with package None outside any
        package, and directory the one above the package root, or the
        file's own outside any package
    """

    directory, filename = os.path.split(os.path.abspath(ki_path))
    stem = os.path.splitext(filename)[0]

    parts = []
    while _is_package_dir(directory):
        directory, segment = os.path.split(directory)
        if not segment:
            break
        parts.insert(0, segment)

    if stem == '__init__':
        if not parts:
            return SYNTHETIC_MODULE_NAME, None, directory
        name = '.'.join(parts)
        return name, name, directory
    if not parts:
        name = SYNTHETIC_MODULE_NAME if stem == '__main__' else stem
        return name, None, directory
    return '.'.join(parts + [stem]), '.'.join(parts), directory


def _module_for_build(mod_name, package):
    """
    The module a .kio build compiles and runs in, with the package above
    it imported first so the inherited package pragma and relative
    imports resolve as they would in a source load. package is the
    module's own __package__: for a package's __init__ that is the
    module itself, and the one to import is its parent
    """

    parent = mod_name.rpartition('.')[0]
    if parent:
        try:
            importlib.import_module(parent)
        except ImportError as exc:
            warn(f"parent package {parent!r} of {mod_name!r} is not"
                 f" importable ({exc}); compiling without its package"
                 " pragma")
    return new_module(mod_name, package=package, system=False)


@contextmanager
def module_build(ki_path, mod_name, source_filename):
    """
    The module a .kio build of ki_path compiles and runs in, initialized
    from ki_path, with the directory an import would search on sys.path
    for the duration when mod_name is None and that directory is not
    already there

    :param ki_path: path to the source file
    :param mod_name: module name to compile under, or None to derive it
        from the path
    :param source_filename: logical source path for diagnostics, or None
        for ki_path
    :return: context manager yielding (module, display filename)
    """

    display = source_filename if source_filename is not None else ki_path
    search = None

    if mod_name is None:
        mod_name, package, directory = module_identity(ki_path)
        if directory not in sys.path:
            search = directory
    else:
        package = mod_name.rpartition('.')[0] or None

    if search is not None:
        sys.path.insert(0, search)
    try:
        mod = _module_for_build(mod_name, package)
        init_module(mod, ki_path, spec=None)
        yield mod, display
    finally:
        if search is not None and search in sys.path:
            sys.path.remove(search)


def compile_ki_file_to_kio(
        ki_path,
        kio_dest,
        mod_name=None,
        source_filename=None):
    """
    Read each top-level form from a .ki file, compile to expression Code,
    and write a single .kio containing one CODEP body per form.

    The module is compiled under the name an import of ``ki_path`` would
    give it (:func:`module_identity`), with the directory above its
    package root on ``sys.path`` for the build and its parent package
    imported first, so the package pragma in force and a relative import
    in the body are the ones a source load sees. ``mod_name`` overrides
    the derived name; its parent package is the part before the last
    dot, and no directory is added for it.

    Source bytes are always read from ``ki_path``. Each body stores a
    ``filename`` string used when the .kio is loaded so ``Code.filename`` and
    native tracebacks refer to that path. By default this is ``ki_path``. If
    ``source_filename`` is set (for example a stable path for distributed
    packages), it is stored instead; line and column metadata still refer to
    the same text as ``ki_path``, so that file must have identical contents at
    runtime for ``linecache`` and traceback source lines to resolve. Relative
    paths depend on the process current working directory.

    The forms run on the demand path, as under a synchronous Python
    entry, so a form that suspends raises KoskariSyncViolation; see
    :func:`compile_ki_file_to_kio_async` for a build on the event loop.

    :param ki_path: path to Koskari source file to open and compile
    :param kio_dest: output .kio path or writable binary stream
    :param mod_name: module name to compile under, or None to derive it
        from the path
    :param source_filename: optional string stored per body as the logical
        source path for diagnostics when it differs from ``ki_path``
    """

    with module_build(ki_path, mod_name, source_filename) as (mod, display):
        with source_open(ki_path) as source_stream:
            bodies = compile_top_level_to_codes(mod, display, source_stream)

    # stamped from the source as it was compiled, so a loader can tell
    # this file apart from one left behind by an older copy of the .ki
    KioFile.from_codes(
        bodies, meta=KioMeta.for_source(ki_path),
        module_name=mod.__name__).write(kio_dest)


async def compile_ki_file_to_kio_async(
        ki_path,
        kio_dest,
        mod_name=None,
        source_filename=None):
    """
    As compile_ki_file_to_kio, with each form awaited on the event loop
    as a script's forms are, so a form may suspend

    :param ki_path: path to Koskari source file to open and compile
    :param kio_dest: output .kio path or writable binary stream
    :param mod_name: module name to compile under, or None to derive it
        from the path
    :param source_filename: optional string stored per body as the logical
        source path for diagnostics when it differs from ``ki_path``
    """

    with module_build(ki_path, mod_name, source_filename) as (mod, display):
        with source_open(ki_path) as source_stream:
            bodies = await compile_top_level_to_codes_async(
                mod, display, source_stream)

    # stamped from the source as it was compiled, so a loader can tell
    # this file apart from one left behind by an older copy of the .ki
    KioFile.from_codes(
        bodies, meta=KioMeta.for_source(ki_path),
        module_name=mod.__name__).write(kio_dest)


def compile_ki_source_to_kio(
        source_text,
        kio_dest,
        mod_name=SYNTHETIC_MODULE_NAME,
        source_filename=None):
    """
    Compile Koskari source text to a single .kio with one CODEP body per form.

    Same semantics as compile_ki_file_to_kio except input is a string. The
    logical filename for diagnostics and embedded ``Code.filename`` is
    ``source_filename`` when set, otherwise a placeholder string. No
    source stamp is recorded, so the loader treats the file as stale
    beside a sibling .ki.

    :param source_text: Koskari source string
    :param kio_dest: output .kio path or writable binary stream
    :param mod_name: synthetic module name for compiled fragments
    :param source_filename: logical path for errors and stored filenames
    """

    display = source_filename if source_filename is not None else '<compile_ki_source>'

    mod = new_module(mod_name, system=False)
    init_module(mod, display, spec=None)

    source_stream = source_str(source_text, display)
    bodies = compile_top_level_to_codes(mod, display, source_stream)

    KioFile.from_codes(bodies, module_name=mod.__name__).write(kio_dest)


# The end.
