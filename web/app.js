/* 目录缓存前端：拉取 /api/entries 与 /api/stats，按条渲染命中次数；
 * 提供加入、查询与每行快捷查询。所有动态文本用 textContent 注入，避免 XSS。 */
(function () {
  'use strict';

  const $ = (id) => document.getElementById(id);
  const body = $('entries-body');
  const addMsg = $('add-msg');
  const lookupResult = $('lookup-result');
  const addName = $('add-name');
  const nameLen = $('name-len');

  function esc(s) {
    // 仅用于属性/文本兜底；渲染统一走 textContent。
    return String(s);
  }

  function setMessage(el, text, kind) {
    el.textContent = text || '';
    el.className = 'msg' + (kind ? ' ' + kind : '');
  }

  async function getJSON(url) {
    const resp = await fetch(url, { headers: { Accept: 'application/json' } });
    let data = null;
    try { data = await resp.json(); } catch (_) { /* 非 JSON */ }
    if (!resp.ok || (data && data.ok === false)) {
      throw new Error((data && data.error) || ('HTTP ' + resp.status));
    }
    return data;
  }

  async function refreshStats() {
    try {
      const s = await getJSON('/api/stats');
      $('stat-count').textContent = String(s.cache_entries ?? s.db_rows ?? 0);
      $('stat-lookups').textContent = String(s.lookups ?? 0);
      $('stat-misses').textContent = String(s.misses ?? 0);
      const rate = typeof s.hit_rate === 'number' ? s.hit_rate : 1;
      const pct = Math.max(0, Math.min(1, rate)) * 100;
      $('stat-rate').textContent = pct.toFixed(1) + '%';
      $('rate-fill').style.width = pct.toFixed(1) + '%';
      const pill = $('health-pill');
      pill.textContent = '服务正常';
      pill.className = 'status-pill ok';
    } catch (e) {
      const pill = $('health-pill');
      pill.textContent = '服务不可用';
      pill.className = 'status-pill bad';
    }
  }

  function renderEntries(entries) {
    if (!Array.isArray(entries) || entries.length === 0) {
      body.innerHTML = '<tr><td colspan="4" class="muted center">暂无目录项，先在上方加入一个名字</td></tr>';
      return;
    }
    // 命中次数高的排前面，便于观察热点长名。
    const sorted = entries.slice().sort((a, b) => (b.hit_count - a.hit_count) || a.name.localeCompare(b.name));
    const frag = document.createDocumentFragment();

    for (const row of sorted) {
      const tr = document.createElement('tr');

      const tdName = document.createElement('td');
      const nameSpan = document.createElement('span');
      nameSpan.className = 'name-text';
      nameSpan.textContent = row.name;
      tdName.appendChild(nameSpan);
      const len = typeof row.len === 'number' ? row.len : String(row.name).length;
      const badge = document.createElement('span');
      badge.className = 'len-badge' + (len >= 32 ? ' long' : '');
      badge.textContent = len + ' 字符' + (len >= 32 ? ' · 长名' : '');
      tdName.appendChild(badge);
      tr.appendChild(tdName);

      const tdIno = document.createElement('td');
      tdIno.className = 'mono';
      tdIno.textContent = String(row.ino);
      tr.appendChild(tdIno);

      const tdHits = document.createElement('td');
      const hits = document.createElement('span');
      hits.className = 'hits' + (row.hit_count > 0 ? ' has' : '');
      hits.textContent = String(row.hit_count);
      tdHits.appendChild(hits);
      tr.appendChild(tdHits);

      const tdOp = document.createElement('td');
      const btn = document.createElement('button');
      btn.type = 'button';
      btn.className = 'btn small';
      btn.textContent = '查询命中';
      btn.addEventListener('click', () => doLookup(row.name));
      tdOp.appendChild(btn);
      tr.appendChild(tdOp);

      frag.appendChild(tr);
    }
    body.replaceChildren(frag);
  }

  async function refreshEntries() {
    try {
      const data = await getJSON('/api/entries');
      renderEntries(data.entries || []);
    } catch (e) {
      body.innerHTML = '<tr><td colspan="4" class="muted center">加载失败：' + esc(e.message) + '</td></tr>';
    }
  }

  async function refreshAll() {
    await Promise.all([refreshStats(), refreshEntries()]);
  }

  async function doLookup(name) {
    lookupResult.className = 'lookup-result';
    lookupResult.textContent = '查询中：' + name;
    try {
      const data = await getJSON('/api/lookup?name=' + encodeURIComponent(name));
      if (data.found) {
        lookupResult.className = 'lookup-result hit';
        lookupResult.innerHTML = '';
        const strong = document.createElement('strong');
        strong.textContent = '命中';
        lookupResult.appendChild(strong);
        lookupResult.appendChild(document.createTextNode('：「' + name + '」→ 节点号 ' + data.ino));
      } else {
        lookupResult.className = 'lookup-result miss';
        lookupResult.textContent = '未命中：「' + name + '」不在缓存中（返回 -1）';
      }
      await refreshAll();
    } catch (e) {
      lookupResult.className = 'lookup-result miss';
      lookupResult.textContent = '查询失败：' + e.message;
    }
  }

  $('add-name').addEventListener('input', () => {
    nameLen.textContent = String(addName.value.length);
  });

  $('add-form').addEventListener('submit', async (ev) => {
    ev.preventDefault();
    const name = addName.value;
    const ino = $('add-ino').value;
    if (!name || name.length < 1 || name.length > 64) {
      setMessage(addMsg, '名字长度必须在 1..64 字符之间（当前 ' + name.length + '）', 'err');
      return;
    }
    setMessage(addMsg, '加入中…', '');
    try {
      const resp = await fetch('/api/entries', {
        method: 'POST',
        headers: { 'Content-Type': 'application/x-www-form-urlencoded' },
        body: new URLSearchParams({ name: name, ino: ino }).toString(),
      });
      const data = await resp.json();
      if (!resp.ok || data.ok === false) throw new Error(data.error || ('HTTP ' + resp.status));
      setMessage(addMsg,
        (data.created ? '已加入' : '名字已存在（幂等，保留原节点号）') +
        '：「' + data.name + '」→ ino ' + data.ino, 'ok');
      addName.value = '';
      $('add-ino').value = '';
      nameLen.textContent = '0';
      await refreshAll();
    } catch (e) {
      setMessage(addMsg, '加入失败：' + e.message, 'err');
    }
  });

  $('lookup-form').addEventListener('submit', (ev) => {
    ev.preventDefault();
    const name = $('lookup-name').value;
    if (!name) { lookupResult.className = 'lookup-result miss'; lookupResult.textContent = '请输入名字'; return; }
    doLookup(name);
  });

  $('refresh-btn').addEventListener('click', refreshAll);

  refreshAll();
  setInterval(refreshAll, 2000);
})();
