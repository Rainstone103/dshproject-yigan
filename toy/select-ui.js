(function(){
  'use strict';
  let active = null;
  function labelFor(sel){
    const label = sel.closest('label');
    const span = label && label.querySelector(':scope > span');
    return (span && span.textContent.trim()) || sel.getAttribute('aria-label') || '选择';
  }
  function refreshOne(sel){
    const wrap = sel.closest('.select-wrap');
    if (!wrap) return;
    const btn = wrap.querySelector('.custom-select-btn');
    const opt = sel.options[sel.selectedIndex];
    if (btn) btn.textContent = opt ? opt.textContent : '请选择';
    btn && btn.classList.toggle('placeholder', !opt);
  }
  window.refreshSelectLabels = function(){
    document.querySelectorAll('.select-wrap > select').forEach(refreshOne);
  };
  function open(sel){
    const modal = document.getElementById('customSelectModal');
    const title = document.getElementById('customSelectTitle');
    const list = document.getElementById('customSelectList');
    if (!modal || !list) return;
    active = sel;
    title.textContent = labelFor(sel);
    list.innerHTML = [...sel.options].map((o, i) => `<button type="button" class="custom-select-item${i === sel.selectedIndex ? ' active' : ''}" ${o.disabled ? 'disabled' : ''} data-value="${String(o.value).replace(/"/g,'&quot;')}">${o.textContent}</button>`).join('');
    list.querySelectorAll('[data-value]').forEach((b) => b.addEventListener('click', () => {
      sel.value = b.dataset.value;
      refreshOne(sel);
      sel.dispatchEvent(new Event('change', { bubbles: true }));
      close();
    }));
    modal.classList.add('show');
  }
  function close(){ const m=document.getElementById('customSelectModal'); if(m)m.classList.remove('show'); active=null; }
  function enhance(sel){
    if (sel.dataset.customSelect) return;
    /* 带 hidden 的 select 是纯数据容器（游戏用它存座位类型等），
     * 用户看不见也不该看见。给它加按钮会凭空多出一个空选框。 */
    if (sel.hasAttribute('hidden')) return;
    sel.dataset.customSelect = '1';
    const wrap = document.createElement('span');
    wrap.className = 'select-wrap';
    sel.parentNode.insertBefore(wrap, sel);
    wrap.appendChild(sel);
    sel.classList.add('native-select-hidden');
    const btn = document.createElement('button');
    btn.type = 'button'; btn.className = 'custom-select-btn';
    btn.setAttribute('aria-haspopup', 'listbox');
    btn.addEventListener('click', () => open(sel));
    wrap.appendChild(btn);
    refreshOne(sel);
  }
  function ensureModal(){
    if (document.getElementById('customSelectModal')) return;
    document.body.insertAdjacentHTML('beforeend', `<div class="overlay" id="customSelectModal"><div class="modal protocol-modal custom-select-modal"><div class="modal-head"><div><div class="eyebrow">SELECT</div><h2 id="customSelectTitle">选择</h2></div><button class="x" id="customSelectClose">✕</button></div><div class="custom-select-list" id="customSelectList"></div><div class="modal-actions"><button class="ghost" id="customSelectCancel">取消</button></div></div></div>`);
    document.getElementById('customSelectClose').addEventListener('click', close);
    document.getElementById('customSelectCancel').addEventListener('click', close);
    document.getElementById('customSelectModal').addEventListener('click', (e) => { if (e.target.id === 'customSelectModal') close(); });
  }
  function boot(){
    /* 所有设备都用自定义选择器。
     *
     * 原生 <select> 在 Toy 容器里有三个问题：
     *   1. 样式不可控 —— 系统渲染的下拉和整体深色主题割裂
     *   2. 部分安卓 WebView 会弹出系统级全屏选择框，盖住球台
     *   3. 选项里带「（本周剩 3 局）」这类长文本时会被截断
     *
     * body.toy-touch 仍然标记，供其它样式区分触屏布局，
     * 但不再作为启用自定义选择器的条件。 */
    var touch = ('ontouchstart' in window) ||
                (navigator.maxTouchPoints > 0) ||
                /Android|iPhone|iPad|iPod|Mobile/i.test(navigator.userAgent);
    if (touch) document.body.classList.add('toy-touch');

    ensureModal();
    document.querySelectorAll('select:not([data-custom-select])').forEach(enhance);

    /* game.js 会在运行中重建座位下拉的 innerHTML（换座位类型、
     * 刷新思考档位时），重建后新 select 没有包 .select-wrap，
     * 就会退回原生控件。用 MutationObserver 自动补增强，
     * 这样不必在每个 render 函数里手动调用 refreshSelectLabels()。
     *
     * 注意：enhance() 自己会插入节点，会再次触发 observer；
     * 靠 data-custom-select 标记短路，不会无限递归。 */
    if (window.MutationObserver) {
      var pending = false;
      var mo = new MutationObserver(function () {
        if (pending) return;
        pending = true;
        requestAnimationFrame(function () {
          pending = false;
          document.querySelectorAll('select:not([data-custom-select])').forEach(enhance);
        });
      });
      mo.observe(document.body, { childList: true, subtree: true });
    }
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot); else boot();
})();
