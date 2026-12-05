(function () {
  var maxChars = __MAX_CHARS__;
  var includeText = __INCLUDE_TEXT__;
  var MAX_ELEMENTS = 150;

  function clean(value) {
    if (value === null || value === undefined) return "";
    return String(value).replace(/\s+/g, " ").trim();
  }

  function visible(el) {
    if (!el || el.nodeType !== 1) return false;
    var rect = el.getBoundingClientRect();
    if (!rect || rect.width < 2 || rect.height < 2) return false;
    if (rect.bottom < 0 || rect.top > (window.innerHeight || 0) ||
        rect.right < 0 || rect.left > (window.innerWidth || 0)) {
      return false;
    }
    var style = null;
    try { style = window.getComputedStyle(el); } catch (e) {}
    if (!style) return true;
    return style.display !== "none" &&
        style.visibility !== "hidden" &&
        style.visibility !== "collapse" &&
        style.opacity !== "0";
  }

  function label(el) {
    var value = el.getAttribute && (el.getAttribute("aria-label") ||
        el.getAttribute("title") || el.getAttribute("placeholder") ||
        el.getAttribute("alt") || el.getAttribute("name"));
    if (!value && el.tagName === "INPUT") {
      var type = (el.type || "text").toLowerCase();
      if (type === "submit" || type === "button" || type === "reset") {
        value = el.value;
      }
    }
    if (!value) value = el.innerText || el.textContent || el.value || "";
    return clean(value).slice(0, 160);
  }

  function role(el) {
    var explicit = el.getAttribute && el.getAttribute("role");
    if (explicit) return clean(explicit);
    var tag = (el.tagName || "").toLowerCase();
    if (tag === "a") return "link";
    if (tag === "button") return "button";
    if (tag === "input") {
      var type = (el.type || "text").toLowerCase();
      if (type === "checkbox") return "checkbox";
      if (type === "radio") return "radio";
      if (type === "submit" || type === "button" || type === "reset") {
        return "button";
      }
      return "input";
    }
    if (tag === "textarea") return "textarea";
    if (tag === "select") return "select";
    if (tag === "summary") return "summary";
    return tag;
  }

  try {
    var old = document.querySelectorAll("[data-agent-ref]");
    for (var oi = 0; oi < old.length; oi++) {
      old[oi].removeAttribute("data-agent-ref");
    }
  } catch (e) {}

  var lines = [];
  lines.push("url: " + (location.href || ""));
  lines.push("title: " + clean(document.title));
  lines.push("interactive:");

  var selector = [
    "a[href]", "button", "input", "textarea", "select", "summary",
    "[role=button]", "[role=link]", "[role=checkbox]", "[role=radio]",
    "[role=switch]", "[role=tab]", "[role=menuitem]", "[role=option]",
    "[contenteditable=true]", "[onclick]"
  ].join(",");

  var nodes = [];
  try { nodes = document.querySelectorAll(selector); } catch (e) {}
  var ref = 0;
  for (var i = 0; i < nodes.length && ref < MAX_ELEMENTS; i++) {
    var el = nodes[i];
    if (!visible(el)) continue;
    var r = el.getBoundingClientRect();
    var name = label(el);
    var kind = role(el);
    if (!name && kind !== "input" && kind !== "textarea" &&
        kind !== "select") {
      continue;
    }
    ref++;
    try { el.setAttribute("data-agent-ref", String(ref)); } catch (e) {}
    var extra = "";
    var 中心X = Math.round(r.left + r.width / 2);
    var 中心Y = Math.round(r.top + r.height / 2);
    extra += " center=" + 中心X + "," + 中心Y;
    if (el.tagName === "INPUT") {
      var type = (el.type || "text").toLowerCase();
      extra += " type=" + type;
      if (type === "password") {
        extra += " value=\"***\"";
      } else if (el.value !== undefined && el.value !== "") {
        extra += " value=" + JSON.stringify(clean(el.value).slice(0, 120));
      }
      if (el.checked) extra += " checked=true";
    } else if (el.tagName === "TEXTAREA") {
      if (el.value) {
        extra += " value=" + JSON.stringify(clean(el.value).slice(0, 120));
      }
    } else if (el.tagName === "SELECT") {
      extra += " value=" + JSON.stringify(clean(el.value).slice(0, 120));
    } else if (el.tagName === "A" && el.href) {
      extra += " href=" + JSON.stringify(String(el.href).slice(0, 200));
    }
    if (el.disabled) extra += " disabled=true";
    lines.push("[" + ref + "] " + kind + " " + JSON.stringify(name) + extra);
  }
  if (ref === 0) {
    lines.push("(no visible interactive elements)");
  }

  if (includeText) {
    var text = "";
    try {
      text = (document.body && (document.body.innerText ||
          document.body.textContent)) || "";
    } catch (e) {}
    text = String(text).replace(/\r/g, "").replace(/\n{3,}/g, "\n\n").trim();
    if (text.length > maxChars) {
      text = text.slice(0, maxChars) + "\n... (truncated)";
    }
    lines.push("text:");
    lines.push(text);
  }
  return lines.join("\n");
})()
