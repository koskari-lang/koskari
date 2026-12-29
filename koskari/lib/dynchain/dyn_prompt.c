/*
  This library is free software; you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation; either version 3 of the License, or
  (at your option) any later version.

  This library is distributed in the hope that it will be useful, but
  WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
  General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this library; if not, see <http://www.gnu.org/licenses/>.
*/


/**
  Included by dynchain.c. The KOS_DYN_PROMPT node: the reset delimiter.
  The frame called on it, the reset's body or a shift's handler, ends
  it when it returns.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === KosDynPrompt implementation === */


/**
   Allocate a PROMPT delimiter. It owns no operands: the region's are
   in the frames above it, the reset's body first among them.
   Callers: kos_dyn_push_prompt.
*/
KosDynPrompt *kos_dynprompt_new(KosDynNode *parent, PyObject *tag) {

  KosDynPrompt *prompt = kos_dynnode_alloc(KOS_DYN_PROMPT);
  if (! prompt)
    return NULL;

  kos_dynnode_init(prompt, KOS_DYN_PROMPT, parent,
                   0);
  KosDynPrompt_TAG(prompt) = Py_XNewRef(tag);
  return prompt;
}


/**
   The copy of a live prompt that a continuation's template holds: the
   same tag, by a reference of its own. Callers: kos_dyn_capture.
*/
static KosDynPrompt *kos_dynprompt_capture(KosDynPrompt *prompt) {

  KosDynPrompt *clone = kos_dynnode_clone_base_minor(prompt);
  if (! clone)
    return NULL;

  KosDynPrompt_TAG(clone) = Py_XNewRef(KosDynPrompt_TAG(prompt));
  return clone;
}


/**
   The copy of a template's prompt that an application attaches: the
   same tag, by a reference of its own. Callers: kos_dyn_apply.
*/
static KosDynPrompt *kos_dynprompt_apply(KosDynPrompt *prompt) {

  KosDynPrompt *clone = kos_dynnode_clone_base_minor(prompt);
  if (! clone)
    return NULL;

  KosDynPrompt_TAG(clone) = Py_XNewRef(KosDynPrompt_TAG(prompt));
  return clone;
}


/**
   Release the tag and return the node to the freelist.
*/
void kos_dynprompt_free(KosDynPrompt *prompt) {
  if (! prompt)
    return;

  Py_CLEAR(KosDynPrompt_TAG(prompt));
  kos_dynnode_return_minor((KosDynNode *) prompt);
}


static int dynnode_to_dict_prompt(KosDynNode *node, PyObject *data) {

  return snapshot_set_obj(data, "tag",
                          KosDynPrompt_TAG((KosDynPrompt *) node));
}


/**
   Push a prompt as dyn_top. A prompt owns no segment and introduces
   no namespace, so no live register moves: the push is the link and
   the namespace fill every non-frame node carries, a reference to the
   live one. tag is consumed: the prompt holds the caller's reference.
   Callers: opcode RESET. Returns the prompt, or NULL with PyErr set.
*/
KosDynPrompt *kos_dyn_push_prompt(KosContext *ctx, PyObject *tag) {

  // CONTEXT: dirty, touches context directly
  KosDynPrompt *prompt = kos_dynprompt_new(KosContext_DYN_TOP(ctx), NULL);
  if (! prompt) {
    Py_XDECREF(tag);
    return NULL;
  }

  KosDynPrompt_TAG(prompt) = tag;
  KosDynNode_NS((KosDynNode *) prompt) =
      Py_XNewRef(KosContext_NAMESPACE(ctx));
  KosContext_DYN_TOP(ctx) = (KosDynNode *) prompt;
  return prompt;
}


/**
   Pop the prompt when top, through the shared unlink
   (kos_dyn_unlink_top).
*/
int kos_dyn_pop_prompt(KosContext *ctx, KosDynPrompt *prompt) {
  KosOpResult kr;

  if (! KosContext_DYN_TOP(ctx) || KosContext_DYN_TOP(ctx) != (KosDynNode *) prompt) {
    PyErr_SetString(
        PyExc_RuntimeError, "PROMPT node is not at top of chain");
    return -1;
  }

  /* a prompt's leave is synchronous: NORMAL or an error */
  kr = kos_dyn_unlink_top(ctx, KOS_XFER_EVENT_NONE);
  if (kr.kind == KOS_RES_NORMAL)
    return 0;
  Py_XDECREF(kr.val);
  if (! PyErr_Occurred())
    PyErr_SetString(PyExc_SystemError,
                    "kos_dyn_pop_prompt: leave did not complete");
  return -1;
}


/* === GC traversal === */


/**
   GC traverse a KOS_DYN_PROMPT: the tag. A prompt owns no segment.
*/
static int dynnode_traverse_prompt(KosDynNode *node, visitproc visit, void *arg) {
  Py_VISIT(KosDynPrompt_TAG(node));
  return 0;
}


// The end.
