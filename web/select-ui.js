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
    ensureModal();
    document.querySelectorAll('select:not([data-custom-select]):not([hidden]):not(.seat-native)').forEach(enhance);
  }
  if (document.readyState === 'loading') document.addEventListener('DOMContentLoaded', boot); else boot();
})();
/* Move legacy WebView localStorage out of /data/data into shared Downloads. */
(function migrateLegacyStore(){
  try{
    if(window.Android && typeof window.Android.storeGet==='function' && typeof window.Android.storeSet==='function'){
      const keys=[];
      for(let i=0;i<localStorage.length;i++){ const k=localStorage.key(i); if(k) keys.push(k); }
      for(const k of keys){
        if(!window.Android.storeGet(k)) window.Android.storeSet(k, localStorage.getItem(k)||'');
      }
      localStorage.clear();
    }
  }catch(e){}
})();
