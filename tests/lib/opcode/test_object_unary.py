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
Tests for OBJECT_STR, OBJECT_FORMAT, OBJECT_FORMAT_CONST, OBJECT_LEN opcodes.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""

import pytest

from tests import make_callable
from tests.lib.opcode import CevalTest, build_expr


pytestmark = pytest.mark.phase_lib


class TestObjectUnaryOpcodes(CevalTest):
    """
    Tests for OBJECT_STR, OBJECT_FORMAT, OBJECT_FORMAT_CONST, OBJECT_LEN,
    OBJECT_NOT, OBJECT_TRUTH,
    OBJECT_TYPE, OBJECT_VARS, OBJECT_REPR, OBJECT_ITER,
    OBJECT_BIT_INVERT, OBJECT_DIR
    """

    async def test_object_str(self):
        code, ns = build_expr([
            ["CONST", "hello"],
            ["OBJECT_STR", 1],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), "hello")


    async def test_object_format_unary(self):
        code, ns = build_expr([
            ["CONST", 99],
            ["OBJECT_FORMAT", 1],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), "99")


    async def test_object_format_binary(self):
        code, ns = build_expr([
            ["CONST", 7],
            ["CONST", "04d"],
            ["OBJECT_FORMAT", 2],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), "0007")


    async def test_object_format_const(self):
        code, ns = build_expr([
            ["CONST", 7],
            ["OBJECT_FORMAT_CONST", "04d"],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), "0007")


    async def test_object_format_invalid_arg_raises_runtime_error(self):
        code, ns = build_expr([
            ["CONST", 9],
            ["OBJECT_FORMAT", 3],
            ["RETURN", 1],
        ])
        with self.assertRaises(RuntimeError):
            await make_callable(code, ns)()


    async def test_object_len(self):
        code, ns = build_expr([
            ["CONST", [1, 2, 3]],
            ["OBJECT_LEN", 0],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), 3)


    async def test_object_not(self):
        code, ns = build_expr([
            ["CONST", False],
            ["OBJECT_NOT", 0],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), True)


    async def test_object_truth(self):
        code, ns = build_expr([
            ["CONST", []],
            ["OBJECT_TRUTH", 0],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), False)


    async def test_object_not_of_int_and_none(self):
        for value, expected in ((0, True), (7, False), (None, True)):
            code, ns = build_expr([
                ["CONST", value],
                ["OBJECT_NOT", 0],
                ["RETURN", 1],
            ])
            self.assertIs(await make_callable(code, ns)(), expected)


    async def test_object_truth_of_int_and_none(self):
        for value, expected in ((0, False), (7, True), (None, False)):
            code, ns = build_expr([
                ["CONST", value],
                ["OBJECT_TRUTH", 0],
                ["RETURN", 1],
            ])
            self.assertIs(await make_callable(code, ns)(), expected)


    async def test_object_not_propagates_the_bool_error(self):
        class Tacos:
            def __bool__(self):
                raise ValueError("no tacos today")

        code, ns = build_expr([
            ["CONST", Tacos()],
            ["OBJECT_NOT", 0],
            ["RETURN", 1],
        ])
        with self.assertRaises(ValueError):
            await make_callable(code, ns)()


    async def test_object_truth_propagates_the_bool_error(self):
        class Tacos:
            def __bool__(self):
                raise ValueError("no tacos today")

        code, ns = build_expr([
            ["CONST", Tacos()],
            ["OBJECT_TRUTH", 0],
            ["RETURN", 1],
        ])
        with self.assertRaises(ValueError):
            await make_callable(code, ns)()


    async def test_object_type(self):
        code, ns = build_expr([
            ["CONST", 42],
            ["OBJECT_TYPE", 0],
            ["RETURN", 1],
        ])
        self.assertIs(await make_callable(code, ns)(), int)


    async def test_object_vars(self):
        class ObjWithDict(object):
            pass
        obj = ObjWithDict()
        obj.x = 1
        code, ns = build_expr([
            ["CONST", obj],
            ["OBJECT_VARS", 0],
            ["RETURN", 1],
        ])
        result = await make_callable(code, ns)()
        self.assertEqual(result, {"x": 1})


    async def test_object_vars_without_dict_raises_type_error(self):
        code, ns = build_expr([
            ["CONST", 42],
            ["OBJECT_VARS", 0],
            ["RETURN", 1],
        ])
        with self.assertRaises(TypeError):
            await make_callable(code, ns)()


    async def test_object_vars_propagates_the_lookup_error(self):
        """
        Only a missing __dict__ becomes TypeError; an error raised by the
        lookup itself propagates as raised
        """

        class Broken:
            __slots__ = ()

            @property
            def __dict__(self):
                raise ValueError("no dict today")

        code, ns = build_expr([
            ["CONST", Broken()],
            ["OBJECT_VARS", 0],
            ["RETURN", 1],
        ])
        with self.assertRaises(ValueError):
            await make_callable(code, ns)()


    async def test_object_repr(self):
        code, ns = build_expr([
            ["CONST", 42],
            ["OBJECT_REPR", 0],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), "42")


    async def test_object_iter(self):
        code, ns = build_expr([
            ["CONST", [1, 2]],
            ["OBJECT_ITER", 0],
            ["RETURN", 1],
        ])
        result = await make_callable(code, ns)()
        self.assertEqual(list(result), [1, 2])


    async def test_object_iter_kos_agen_passthrough(self):
        """
        OBJECT_ITER passes a koskari AsyncGenerator through as itself:
        native iteration, never demand-wrapped
        """

        gen_code, gen_ns = build_expr([
            ["CONST", 1],
            ["YIELD", 1],
            ["RETURN", 0],
        ])
        gen = make_callable(gen_code, gen_ns)()

        code, ns = build_expr([
            ["VAR", "g"],
            ["OBJECT_ITER", 0],
            ["RETURN", 1],
        ], values={"g": gen})
        result = await make_callable(code, ns)()
        self.assertIs(result, gen)


    async def test_object_iter_refuses_a_non_iterator_from_aiter(self):
        """
        OBJECT_ITER refuses what __aiter__ returned when it is no
        iterator of either protocol
        """

        sentinel_iter = object()

        class HasAiter:
            def __aiter__(self):
                return sentinel_iter

        code, ns = build_expr([
            ["VAR", "a"],
            ["OBJECT_ITER", 0],
            ["RETURN", 1],
        ], values={"a": HasAiter()})
        with self.assertRaisesRegex(
                TypeError,
                r"iter\(\) returned non-iterator of type 'object'"):
            await make_callable(code, ns)()


    async def test_object_iter_accepts_either_protocol_from_either_method(self):
        """
        OBJECT_ITER hands back the iterator __iter__ or __aiter__
        returned, whether it steps by __next__ or by __anext__
        """

        class SyncIterator:
            def __next__(self):
                raise StopIteration

        class AsyncIterator:
            async def __anext__(self):
                raise StopAsyncIteration

        for method in ("__iter__", "__aiter__"):
            for kind in (SyncIterator, AsyncIterator):
                with self.subTest(method=method, kind=kind.__name__):
                    made = kind()
                    source = type(
                        "Source", (), {method: lambda self: made})()
                    code, ns = build_expr([
                        ["VAR", "a"],
                        ["OBJECT_ITER", 0],
                        ["RETURN", 1],
                    ], values={"a": source})
                    result = await make_callable(code, ns)()
                    self.assertIs(result, made)


    async def test_var_iter(self):
        """
        VAR_ITER: fused name load plus uniform acquisition
        """

        code, ns = build_expr([
            ["VAR_ITER", "a"],
            ["RETURN", 1],
        ], values={"a": [1, 2]})
        result = await make_callable(code, ns)()
        self.assertEqual(list(result), [1, 2])


    async def test_var_iter_kos_agen_passthrough(self):
        gen_code, gen_ns = build_expr([
            ["CONST", 1],
            ["YIELD", 1],
            ["RETURN", 0],
        ])
        gen = make_callable(gen_code, gen_ns)()

        code, ns = build_expr([
            ["VAR_ITER", "g"],
            ["RETURN", 1],
        ], values={"g": gen})
        result = await make_callable(code, ns)()
        self.assertIs(result, gen)


    async def test_fast_iter(self):
        """
        FAST_ITER: fused slot load plus uniform acquisition
        """

        code, ns = build_expr([
            ["FAST_ITER", 0],
            ["RETURN", 1],
        ], values={"a": [3, 4]})
        result = await make_callable(code, ns)()
        self.assertEqual(list(result), [3, 4])


    async def test_object_bit_invert(self):
        code, ns = build_expr([
            ["CONST", 0],
            ["OBJECT_BIT_INVERT", 0],
            ["RETURN", 1],
        ])
        self.assertEqual(await make_callable(code, ns)(), -1)


    async def test_object_dir(self):
        code, ns = build_expr([
            ["CONST", 42],
            ["OBJECT_DIR", 0],
            ["RETURN", 1],
        ])
        result = await make_callable(code, ns)()
        self.assertIsInstance(result, list)
        self.assertIn("real", result)


# The end.
