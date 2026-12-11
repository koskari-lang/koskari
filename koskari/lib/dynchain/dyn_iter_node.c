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
  Included by dynchain.c. The FOREACH node's step request: setting,
  finishing and the exception that ends its step.

  :author: Christopher O'Brien <obriencj@gmail.com>
  :license: GNU General Public License v3
*/

/* === The FOREACH region's request === */


/* The for-each set: the one classifier (kos_iter_request_set_next),
   out of line for the region. */
void kos_dyn_iter_request_set_iter(KosIterRequest *req, PyObject *iter) {

  uint64_t ver = 0;

  /* the version is taken ahead of the classification it guards. A
     type that can change and has none is given one no type holds, so
     every step classifies it again. */
  if (iter) {
    PyTypeObject *tp = Py_TYPE(iter);

    ver = kos_type_version_assign(tp);
    if (! ver && ! kos_type_is_immutable(tp))
      ver = UINT32_MAX;
  }
  kos_iter_request_set_next(req, iter);
  req->type_version = (uint32_t) ver;
}


void kos_dyn_iter_request_finish_req(KosIterRequest *req, int exhausted) {
  if (req->islots)
    kos_iter_finish(req->iter, req->islots, exhausted);
}


// The end.
