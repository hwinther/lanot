import assert from "node:assert/strict";
import { test } from "node:test";
import { hubPause, reconcile } from "../src/hub.js";

const device = (status) => ({ about: { status } });

test("the list is asked for every 5 seconds, sooner while the hub is checking, later when it is gone", () => {
  assert.equal(hubPause(0, []), 5000);
  assert.equal(hubPause(0, [device("online"), device("offline")]), 5000);
  assert.equal(hubPause(0, [device("online"), device("unknown")]), 1000);
  assert.deepEqual(
    [1, 2, 3, 4, 5, 6, 100].map((failures) => hubPause(failures, [device("unknown")])),
    [3000, 5000, 10000, 20000, 30000, 30000, 30000],
  );
});

// As much of an element as reconcile() uses. Counts what it does to the page.
function rig() {
  const parent = {
    children: [],
    changes: 0,
    insertBefore(element, next) {
      this.changes += 1;
      this.children = this.children.filter((child) => child !== element);
      this.children.splice(next ? this.children.indexOf(next) : this.children.length, 0, element);
    },
  };
  const cards = new Map();
  const make = ({ id }) => {
    const element = { id, remove: () => (parent.children = parent.children.filter((child) => child !== element)) };
    return { element, update: ({ text }) => (element.text = text) };
  };
  const show = (...items) => {
    parent.changes = 0;
    const list = items.map((item) => ({ id: item[0], text: item }));
    reconcile(parent, cards, list, (item) => item.id, make);
    return parent.children.map((child) => child.text).join(" ");
  };
  return { parent, cards, show };
}

test("cards that stay are the same elements and are not moved", () => {
  const { parent, cards, show } = rig();
  assert.equal(show("a1", "b1", "d1"), "a1 b1 d1");
  const [a, b, d] = parent.children;
  assert.equal(show("a2", "b2", "d2"), "a2 b2 d2");
  assert.equal(parent.changes, 0);
  assert.equal(show("a2", "b2", "c2", "d2"), "a2 b2 c2 d2");
  assert.equal(parent.changes, 1);
  assert.equal(show("b3", "c3", "d3"), "b3 c3 d3");
  assert.equal(parent.changes, 0);
  assert.equal(parent.children[0], b);
  assert.equal(parent.children[2], d);
  show("a4", "b4");
  assert.notEqual(parent.children[0], a);
  show();
  assert.equal(parent.children.length + cards.size, 0);
});
