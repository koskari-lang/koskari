# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
koskari.asyncio

Python asyncio support for Koskari. Primarily focuses on compatability with
asyncio loops which specifically check for the Python coroutine type.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from functools import update_wrapper
from json import loads as _json_loads

from koskari.bootstrap import add_builtin_type, builtin


__all__ = (
    "ProcessResult",
    "as_coroutine",
    "coroutine_fn",
    "create_task",
    "run_process",
    "run_until_complete",
)


# the stdlib module this one fronts, imported on first use so a process
# that never runs a loop never loads it or the sixty modules behind it
stdlib_asyncio = None


def load_asyncio():
    """
    The asyncio module, imported on the first call and kept
    """

    global stdlib_asyncio
    if stdlib_asyncio is None:
        import asyncio
        stdlib_asyncio = asyncio
    return stdlib_asyncio


async def as_coroutine(awaitable):
    """
    Convert an awaitable into a Python coroutine function. This is
    a compatibility layer for asyncio loops which specifically check
    for the coroutine type.
    """

    return await awaitable


@builtin("coroutine-fn")
def coroutine_fn(fn):
    """
    Convert an async function into a Python coroutine function with the
    same required parameters. This is a compatibility layer for asyncio
    loops which specifically check for the coroutine type.

    The result is compiled from a Python syntax tree built for those
    parameters, so a call that leaves one of them out raises TypeError
    when it is made, before any coroutine exists, as a call of fn itself
    does. Whatever else fn takes is passed through variadic parameters,
    present only when fn has optional or variadic parameters of that
    kind, and is checked by fn when the result is awaited.

    The parameters are those fn itself reports, never those of a
    function it wraps, and a fn that reports no signature gets variadic
    parameters alone. fn is kept as __wrapped__ on the result.

    Python allows no function named None, True, False or __debug__, and
    no parameter named __debug__, so a fn with one of those names, or
    with __debug__ as a required parameter, is refused.

    :param fn: the callable the result awaits a call of
    :return: a coroutine function carrying the metadata of fn
    :raises ValueError: when fn is named None, True or False
    :raises SyntaxError: when fn is named __debug__ or requires a
      parameter of that name
    """

    import ast
    from inspect import Parameter, signature

    try:
        found = signature(fn, follow_wrapped=False)
        params = list(found.parameters.values())
    except (TypeError, ValueError):
        params = [
            Parameter("args", Parameter.VAR_POSITIONAL),
            Parameter("kwargs", Parameter.VAR_KEYWORD),
        ]

    # A parameter name need not be a Python identifier: a syntax tree
    # is compiled without that check, where source text would not
    # parse. Only a required parameter is named. An optional one is
    # left to the variadics, so that leaving it out leaves it out of
    # the call of fn as well, and fn supplies its own default.
    formals = ast.arguments(
        posonlyargs=[], args=[], vararg=None, kwonlyargs=[],
        kw_defaults=[], kwarg=None, defaults=[])
    passed = []
    keywords = []
    star = False
    starstar = False
    name = getattr(fn, "__name__", "coroutine_fn")
    taken = {name}

    for p in params:
        required = p.default is Parameter.empty
        value = ast.Name(id=p.name, ctx=ast.Load())

        if p.kind is Parameter.POSITIONAL_ONLY:
            if required:
                taken.add(p.name)
                formals.posonlyargs.append(ast.arg(arg=p.name))
                passed.append(value)
            else:
                star = True

        elif p.kind is Parameter.POSITIONAL_OR_KEYWORD:
            if required:
                taken.add(p.name)
                formals.args.append(ast.arg(arg=p.name))
                passed.append(value)
            else:
                star = True
                starstar = True

        elif p.kind is Parameter.VAR_POSITIONAL:
            star = True

        elif p.kind is Parameter.KEYWORD_ONLY:
            if required:
                taken.add(p.name)
                formals.kwonlyargs.append(ast.arg(arg=p.name))
                formals.kw_defaults.append(None)
                keywords.append(ast.keyword(arg=p.name, value=value))
            else:
                starstar = True

        else:
            starstar = True

    # the names fn and the variadics are bound under in the compiled
    # source, kept clear of the named parameters and of the function's
    # own name
    fresh = []
    for want in ("fn", "args", "kwargs"):
        while want in taken:
            want += "_"
        fresh.append(want)
    target, rest, extra = fresh

    if star:
        formals.vararg = ast.arg(arg=rest)
        passed.append(ast.Starred(
            value=ast.Name(id=rest, ctx=ast.Load()), ctx=ast.Load()))
    if starstar:
        formals.kwarg = ast.arg(arg=extra)
        keywords.append(ast.keyword(
            arg=None, value=ast.Name(id=extra, ctx=ast.Load())))

    # def factory(fn):
    #     async def name(...):
    #         return await fn(...)
    #     return name
    call = ast.Call(
        func=ast.Name(id=target, ctx=ast.Load()),
        args=passed, keywords=keywords)
    wrapper = ast.AsyncFunctionDef(
        name=name, args=formals,
        body=[ast.Return(value=ast.Await(value=call))],
        decorator_list=[], returns=None, type_comment=None)
    factory = ast.FunctionDef(
        name="factory",
        args=ast.arguments(
            posonlyargs=[], args=[ast.arg(arg=target)], vararg=None,
            kwonlyargs=[], kw_defaults=[], kwarg=None, defaults=[]),
        body=[wrapper, ast.Return(value=ast.Name(id=name, ctx=ast.Load()))],
        decorator_list=[], returns=None, type_comment=None)
    if "type_params" in ast.FunctionDef._fields:
        wrapper.type_params = []
        factory.type_params = []
    module = ast.Module(body=[factory], type_ignores=[])
    ast.fix_missing_locations(module)

    scope = {}
    exec(compile(module, "<coroutine-fn>", "exec"), scope)
    return update_wrapper(scope["factory"](fn), fn)


@builtin("create-task")
def create_task(coro):
    """
    Create and schedule a Task from an awaitable, returning the Task
    itself. Tasks are handles: they are excluded from implicit auto-await,
    support cancellation and done-callbacks, and resolve under explicit
    await.

    Python coroutines, Koskari Coroutines, and defers all pass
    asyncio.iscoroutine and schedule directly; exotic non-coroutine
    awaitables are adapted through as_coroutine first. Note that passing
    a defer consumes it -- the Task owns its single shot.
    """

    asyncio = load_asyncio()
    if not asyncio.iscoroutine(coro):
        coro = as_coroutine(coro)
    return asyncio.create_task(coro)


def run_until_complete(loop, coro):
    """
    Run a coroutine until completion. Will automatically convert a defer or
    Koskari Coroutine into a Python coroutine object. Blocks until the
    coroutine completes and returns the result or raises an exception.

    :param loop: The event loop to use. If None, the coroutine runs on
       a fresh loop through asyncio.run, closed when it returns.
    :param coro: The coroutine to run.
    :returns: The result of the coroutine.
    """

    asyncio = load_asyncio()
    if not asyncio.iscoroutine(coro):
        coro = as_coroutine(coro)

    if loop is None:
        return asyncio.run(coro)

    return loop.run_until_complete(coro)


class ProcessResult:
    """
    The captured outcome of a completed subprocess.

    Bundles the argv, exit status, and raw stdout/stderr of a finished
    process in the manner of an HTTP client's Response object: capture
    everything, interpret afterwards. Helpers decode and parse the
    captured stdout; raise_for_status opts into strict exit-status
    handling.
    """

    def __init__(self, args, returncode, stdout, stderr):
        self.args = tuple(args)
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


    def __repr__(self):
        return (f"<ProcessResult {self.args[0]!r}"
                f" returncode={self.returncode}>")


    @property
    def text(self):
        """
        The captured stdout, decoded as utf-8
        """

        return self.stdout.decode()


    @property
    def stderr_text(self):
        """
        The captured stderr, decoded as utf-8
        """

        return self.stderr.decode()


    def json(self):
        """
        The captured stdout parsed as a single JSON document
        """

        return _json_loads(self.text)


    def jsonl(self):
        """
        The captured stdout parsed as JSON Lines: a list with one parsed
        document per non-blank line
        """

        return [_json_loads(line)
                for line in self.text.splitlines()
                if line.strip()]


    def yaml(self):
        """
        The captured stdout parsed as a single YAML document. Requires
        the optional PyYAML package
        """

        try:
            from yaml import safe_load
        except ModuleNotFoundError as exc:
            if exc.name != 'yaml':
                raise

            raise ImportError(
                "ProcessResult.yaml requires the PyYAML package") from None

        return safe_load(self.text)


    def raise_for_status(self):
        """
        Raise CalledProcessError when the process exited nonzero.

        Returns self otherwise, so strict callers can chain, e.g.
        ``(.json (.raise_for_status result))``
        """

        if self.returncode:
            from subprocess import CalledProcessError
            raise CalledProcessError(
                self.returncode, self.args,
                output=self.stdout, stderr=self.stderr)
        return self


add_builtin_type("ProcessResult", ProcessResult)


@builtin("run-process")
async def run_process(*args):
    """
    Run an argv to completion in a subprocess, returning a ProcessResult

    Launches the argv with asyncio, captures stdout and stderr, and
    waits for the process to exit. The exit status is reported on the
    result, never raised; use ProcessResult.raise_for_status for strict
    handling.
    """

    asyncio = load_asyncio()
    proc = await asyncio.create_subprocess_exec(
        *args,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE)
    stdout, stderr = await proc.communicate()

    return ProcessResult(args, proc.returncode, stdout, stderr)


# The end.
