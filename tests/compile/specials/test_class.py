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
Tests for koskari.compile class special form.
"""


import pytest

from tests.dis.dis import dis

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


class TestClassEmpty(SpecialsTestCase):

    async def test_empty_class_binds_and_is_type(self):
        src_str = """
        (build-class C () 5)
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertIsInstance(result, type)
        self.assertEqual(result.__name__, "C")


    async def test_empty_class_is_plain_type(self):
        src_str = """
        (build-class C () 5)
        """
        expr, mod = self.compile_expr(src_str)

        dis(expr.code)

        result = await expr()
        self.assertIs(type(result), type)

        c = result()
        self.assertIsInstance(c, result)


class TestClassBodyBoundRef(SpecialsTestCase):

    async def test_name_bound_to_a_ref_stays_a_class_attribute(self):
        """
        A name the body declares and then binds to a ref is still the
        body's own, and reaches the class with the ref's value
        """

        src_str = """
        (build-class C ()
          (var plain 1)
          (bindq bound (refq y)))
        """
        expr, mod = self.compile_expr(src_str, y=41)
        cls = await expr()
        self.assertEqual(cls.plain, 1)
        self.assertEqual(cls.bound, 41)


class TestClassBodyRefs(SpecialsTestCase):

    async def test_ref_in_body_resolves_past_the_body(self):
        """
        refq inside a class body reaches the enclosing binding even when
        the body declares the same name, and the body's own binding still
        becomes the class attribute
        """

        src_str = """
        (begin
          (var outer 5)
          (var x 9)
          (var C
            (build-class C ()
              (var x 1)
              (var r (refq outer))
              (var s (refq x))))
          #[(attr C x) (deref (attr C r)) (deref (attr C s))])
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, [1, 5, 9])

    async def test_ref_in_body_reaches_the_module_not_the_body(self):
        """
        With no enclosing binding but a module in the chain, refq in a
        body yields the module's cell for the name, which the body's
        own binding leaves empty
        """

        src_str = """
        (begin
          (var C
            (build-class C ()
              (var y 1)
              (var r (refq y))))
          #[(attr C y) (attr (attr C r) empty)])
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, [1, True])


class TestClassQualname(SpecialsTestCase):

    async def test_class_has_qualname_from_form_name(self):
        src_str = """
        (begin
          (var C (build-class C () (var x 1)))
          (attr C __qualname__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "C")

    async def test_class_qualname_not_overwritten_if_declared(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              (var __qualname__ "custom")
              (var x 1)))
          (attr C __qualname__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "custom")


class TestClassModule(SpecialsTestCase):

    async def test_class_has_module_from_compiling_context(self):
        src_str = """
        (begin
          (var C (build-class C () (var x 1)))
          (attr C __module__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "test")

    async def test_class_module_not_overwritten_if_declared(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              (var __module__ "custom.mod")
              (var x 1)))
          (attr C __module__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "custom.mod")


class TestClassDocstring(SpecialsTestCase):

    async def test_class_has_docstring_from_leading_string(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              "hello class doc"
              (var x 1)))
          (attr C __doc__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "hello class doc")


    async def test_class_docstring_only_body(self):
        src_str = """
        (begin
          (var C (build-class C () "only doc"))
          (attr C __doc__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "only doc")

    async def test_class_empty_docstring(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              ""
              (var x 1)))
          (attr C __doc__))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, "")


class TestClassAnnotations(SpecialsTestCase):

    async def test_class_pep526_annotations_dict(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              (var x :: int 1)))
          C)
        """
        expr, mod = self.compile_expr(src_str, int=int)
        C = await expr()
        self.assertEqual(C.__annotations__, {"x": int})

    async def test_class_untyped_define_no_annotations_emitted(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              (var x 1)))
          C)
        """
        expr, mod = self.compile_expr(src_str)
        C = await expr()
        self.assertEqual(getattr(C, "__annotations__", {}), {})


    async def test_class_intenum_with_typed_define(self):
        from enum import IntEnum

        src_str = """
        (begin
          (var E
            (build-class E (IntEnum)
              (var foo :: int 1)))
          E)
        """
        expr, mod = self.compile_expr(src_str, IntEnum=IntEnum, int=int)
        E = await expr()
        self.assertTrue(issubclass(E, IntEnum))
        self.assertEqual(E.foo.value, 1)
        self.assertEqual(E.__annotations__, {'foo': int})
        self.assertFalse(hasattr(E, 'int'))


class TestClassWithAttribute(SpecialsTestCase):

    async def test_class_with_define(self):
        src_str = """
        (begin
          (var C
            (build-class C ()
              (var x 42)))
          C.x)
        """
        expr, mod = self.compile_expr(src_str)

        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


class TestClassWithSuperclass(SpecialsTestCase):

    async def test_class_extends_object(self):
        src_str = """
        (begin
          (var C
            (build-class C (object)
              (var x 1)))
          C.x)
        """

        print(src_str)

        expr, mod = self.compile_expr(src_str, object=object)

        dis(expr.code)

        result = await expr()
        self.assertEqual(1, result)


class TestClassWithInitAndMethods(SpecialsTestCase):

    async def test_class_init_getter_setter_and_direct_attr(self):
        """
        Box has __init__(self, v), get_value(self), set_value(self, new_val).
        Create instance via (Box 10), verify getter and direct attr, set
        to 20, verify both track. Method calls return awaitables; use await.
        """
        src_str = """
        (begin
          (var Box
            (build-class Box ()
              (define [__init__ self v]
                  (set-attr self value v))
              (define [get_value self]
                  (attr self value))
              (define [set_value self new_val]
                  (set-attr self value new_val))))
          (Box 10))
        """
        expr, mod = self.compile_expr(src_str)
        instance = await expr()
        self.assertEqual(await instance.get_value(), 10)
        self.assertEqual(getattr(instance, "value"), 10)
        await instance.set_value(20)
        self.assertEqual(await instance.get_value(), 20)
        self.assertEqual(getattr(instance, "value"), 20)


class TestClassKosCallable(SpecialsTestCase):

    async def test_class_identity(self):
        """
        Koskari-defined class is a plain type with correct name
        """

        src_str = """
        (build-class Foo () 1)
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertIsInstance(result, type)
        self.assertIs(type(result), type)
        self.assertEqual(result.__name__, "Foo")
        self.assertEqual(result.__qualname__, "Foo")
        self.assertEqual(result.__module__, "test")


    async def test_class_metaclass_is_type(self):
        """
        Koskari-defined class has plain type as metaclass
        """

        src_str = """
        (build-class C () 1)
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertIs(type(result), type)


    async def test_call_returns_instance_not_class(self):
        """
        Invoking (Foo) returns an instance, not the class
        """

        src_str = """
        (begin
          (var Foo (build-class Foo () 1))
          (Foo))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertFalse(isinstance(result, type),
                         "(Foo) should return instance, not class")
        self.assertEqual(result.__class__.__name__, "Foo")


    async def test_define_f_call_returns_instance(self):
        """
        (define f (Foo)) binds f to an instance, not the class
        """

        src_str = """
        (begin
          (var Foo (build-class Foo () 1))
          (var f (Foo))
          f)
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertFalse(isinstance(result, type),
                         "f should be instance, not class")
        self.assertEqual(result.__class__.__name__, "Foo")


    async def test_instance_method_is_bound_and_callable(self):
        """
        Instance method access returns bound method; calling it works
        """

        from koskari.lib import BoundMethod

        src_str = """
        (begin
          (var Foo
            (build-class Foo ()
              (define [greet self] "hello")))
          (var inst (Foo))
          inst)
        """
        expr, mod = self.compile_expr(src_str)
        inst = await expr()
        self.assertIsInstance(inst.greet, BoundMethod)
        self.assertIs(inst.greet.__self__, inst)
        result = await inst.greet()
        self.assertEqual(result, "hello")


    async def test_bound_method_receives_self(self):
        """
        Bound method receives self as first argument
        """

        src_str = """
        (begin
          (var Foo
            (build-class Foo ()
              (define [id_self self] self)))
          (var inst (Foo))
          inst)
        """
        expr, mod = self.compile_expr(src_str)
        inst = await expr()
        result = await inst.id_self()
        self.assertIs(result, inst)


class TestClassBytecode(SpecialsTestCase):

    async def test_class_emits_push_pop_collect_build_class(self):
        src_str = """
        (build-class C () (var x 1))
        """
        code = self.compile_to_code(src_str)
        opcodes = [code.oparg(i)[0] for i in range(code.length())]
        self.assertIn(self.opcode_named("PUSH_COLLECT"), opcodes)
        self.assertIn(self.opcode_named("POP_COLLECT"), opcodes)
        self.assertIn(self.opcode_named("BUILD_CLASS"), opcodes)
        self.assertIn(self.opcode_named("BUILD_ARGS"), opcodes)


    def opcode_named(self, name):
        from koskari.lib import OpCode

        return getattr(OpCode, name, None)


# The end.
