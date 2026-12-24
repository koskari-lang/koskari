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
tests.pyodide.first_use_in_task

Koskari first used inside a Pyodide promising task, then used again
from later tasks after that one has ended. Pyodide gives each such task
a thread state of its own and its caller's thread dict, so the record
Koskari keeps in that dict outlives the thread state that made it. An
evaluation in a later task must run under its own thread state, not
the deleted one.

This is a script, run in a Pyodide process of its own by
test_first_use_in_task: the scenario needs a process in which the
first use of Koskari is the task's. It prints DONE and exits 0, or
the process dies on a memory fault.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


from pyodide.code import run_js
from pyodide.ffi import run_sync


SRC = """
(def answer [] "ran")
"""


call_promising = run_js("(p) => p.callPromising()")

keep = []
state = {}


def in_task(work):
    """
    The result of work, run in a promising task of its own
    """

    return run_sync(call_promising(work))


def finish(coro):
    """
    The value of a coroutine that completes without suspending
    """

    try:
        coro.send(None)
    except StopIteration as stop:
        return stop.value

    raise AssertionError("the coroutine suspended")


def setup():
    """
    Import Koskari and load the module under test, the first use of
    Koskari in this process
    """

    from koskari.module import load_module_source_async, new_module

    module = new_module("first_use_in_task")
    finish(load_module_source_async(module, SRC))
    state['module'] = module


def reuse_freed_memory():
    """
    Allocate over the ended task's thread state, filling it with bytes
    that are no valid address
    """

    for size in range(520, 9000, 16):
        keep.extend([bytes([0xf0]) * size for _ in range(6)])


def answer():
    """
    One evaluation of the module's function
    """

    return finish(state['module'].answer())


def main():
    in_task(setup)
    reuse_freed_memory()

    for _ in range(3):
        result = in_task(answer)
        assert result == "ran", result

    print("DONE")


if __name__ == '__main__':
    main()


# The end.
