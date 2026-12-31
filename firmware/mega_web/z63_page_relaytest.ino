    // z63_page_relaytest.ino — ручной тест реле: enterTest/exitTest и страница /relaytest.
    // Часть скетча mega_web: .ino-вкладки склеиваются Arduino IDE в один
    // translation unit (mega_web.ino первым, дальше — по алфавиту),
    // прототипы функций генерируются автоматически.

    // ------------------------- ТЕСТ РЕЛЕ (/relaytest) -------------------------

    void enterTest() {
      if (testMode) { testModeUntil = millis() + TEST_MODE_MS; return; }
      testMode = true;
      logEv('T', 1, 0);
      testModeUntil = millis() + TEST_MODE_MS;
      allRelaysOff();                  // предсказуемое состояние — всё выключено
      appliedBand = -1;                // иначе главная врёт: рисует «on» на
      appliedPort = -1;                // физически выключенном порту
      peerTxNow = true;
      stateVer++;
      lcdDirty = true;
    }
    void exitTest() {
      if (!testMode) return;             // /tmode?on=0 вне теста — не щёлкать
      testMode = false;
      logEv('T', 0, 0);
      appliedBand = -2;                // форсировать resync к реальному состоянию
      stateVer++;
      lcdDirty = true;
    }

    void sendRelayTestPage(Print &c) {
      sendHead(c, "200 OK", "text/html; charset=utf-8");
      c.print(F("<!DOCTYPE html><html><head><meta charset=utf-8>"
                "<meta name=viewport content='width=device-width'>"
                "<title>Тест реле</title><style>"
                "body{background:#222;color:#eee;font-family:sans-serif;text-align:center;margin:10px}"
                ".row{display:flex;gap:6px;justify-content:center;margin:6px 0}"
                ".bn{width:40px;line-height:50px;font-size:12px;color:#999}"
                "button.rel{width:60px;height:50px;border:0;border-radius:8px;cursor:pointer;"
                "font-size:12px;background:#444;color:#ccc}"
                "button.rel.on{background:#2a5;color:#fff}"
                ".ctl{margin:14px 0}button.big{padding:9px 16px;font-size:15px;border:0;"
                "border-radius:8px;cursor:pointer;background:#666;color:#fff;margin:0 5px}"
                "button:disabled{opacity:.35;cursor:not-allowed}#start{background:#a63}"
                "#msg{color:#8f8;min-height:18px}a{color:#8af}.note{color:#aa8;font-size:13px}"
                ".menu{display:flex;gap:10px;flex-wrap:wrap;justify-content:center;"
                "margin-bottom:12px;border-bottom:1px solid #444;padding-bottom:8px}"
                ".menu a{color:#8af;text-decoration:none;font-size:15px;"
                "padding:5px 10px;border-radius:7px}"
                ".menu a.cur{background:#3a5;color:#fff}"
                "</style></head><body>"));
      sendMenu(c, MN_TST);
      c.print(F("<h3>ТЕСТ РЕЛЕ</h3>"
                "<div class=note>Режим включается только кнопкой и с подтверждением. "
                "Штатная логика отключается на 5 мин. При передаче (TX) вход и "
                "переключения запрещены.<br>"
                "Клик — ВКЛ/ВЫКЛ и залипает (зелёный = ON, проверяйте линию). "
                "ПРОГОН — бегущий щелчок по всем 32; &#9654; — по строке.</div>"
                "<div class=ctl><button class=big id=start onclick='startT()'>ВКЛЮЧИТЬ ТЕСТ</button>"
                "<button class='big tctl' disabled onclick='swp()'>ПРОГОН</button>"
                "<button class='big tctl' disabled onclick='off24()'>ВСЕ OFF</button>"
                "<button class='big tctl' disabled onclick='quit()'>ЗАВЕРШИТЬ</button></div>"
                "<div id=grid></div><div id=msg></div>"
                "<script>"
                "var BN=['160M','80M','40M','20M','15M','10M','BANK'],B=[],"
                "g=document.getElementById('grid'),"
                "m=document.getElementById('msg'),busy=0,tm=0,own=0;"
                "for(var b=0;b<7;b++){var n=b<6?4:8,r=document.createElement('div');"
                "r.className='row';"
                "r.innerHTML='<div class=bn>'+BN[b]+'</div>';"
                "for(var p=0;p<n;p++){(function(i){var t=document.createElement('button');"
                "t.className='rel';t.disabled=true;t.innerHTML=nm(i)+'<br>#'+(i+1);"
                "t.onclick=function(){tgl(i)};B.push(t);r.appendChild(t)})(b<6?b*4+p:24+p)}"
                "var sw=document.createElement('button');sw.className='rel';sw.disabled=true;"
                "sw.innerHTML='&#9654;';sw.onclick=(function(s,c){"
                "return function(){swpR(s,c)}})(b<6?b*4:24,n);"
                "r.appendChild(sw);g.appendChild(r)}"
                "function nm(i){return i<24?'P'+(i%4+1):'B'+(i-23)}"
                "function pt(i,o){B[i].className='rel'+(o?' on':'');"
                "B[i].innerHTML=nm(i)+'<br>'+(o?'ON #':'#')+(i+1);}"
                "function ctl(x){var q=document.querySelectorAll('.rel,.tctl');"
                "for(var i=0;i<q.length;i++)q[i].disabled=!x;"
                "document.getElementById('start').style.display=x?'none':'';"
                "if(!x)m.textContent='режим теста выключен';}"
                "function st(){fetch('/trelstate').then(function(r){return r.json()})"
                ".then(function(j){if(j.ok){tm=!!j.t;if(!tm)own=0;"
                "var q=parseInt(j.m,16);"
                "for(var i=0;i<32;i++)pt(i,(q>>i)&1);ctl(tm)}})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function tgl(i){if(!tm)return;"
                "fetch('/trel?i='+i).then(function(r){if(r.status==429)throw 'rate';return r.json()})"
                ".then(function(j){if(j.ok)pt(i,j.on);"
                "else if(j.err=='tx')m.textContent='TX — переключение заморожено до RX';"
                "else m.textContent='не в тесте'})"
                ".catch(function(e){m.textContent=e=='rate'?'слишком часто — подождите':'ERR — сервер молчит'})}"
                "function off24(){if(!tm)return;fetch('/trelall')"
                ".then(function(r){return r.json()})"
                ".then(function(j){if(j.ok)st();"
                "else if(j.err=='tx')m.textContent='TX — переключение заморожено до RX';"
                "else m.textContent='не в тесте'})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function swpR(s,c){if(busy||!tm)return;busy=1;"
                "m.textContent='прогон...';var i=0,e=0;(function nx(){"
                "if(i>=c){busy=0;m.textContent=e?('готово, сбоев '+e):'готово';return}"
                "fetch('/trel?i='+(s+i)+'&v=1').then(function(r){return r.json()})"
                ".then(function(j){if(j.err=='tx'){busy=0;"
                "m.textContent='TX — прогон остановлен до RX (проверьте ON)';st();return}"
                "if(!j.ok)e++;setTimeout(function(){fetch('/trel?i='+(s+i)+'&v=0')"
                ".then(function(r){return r.json()})"
                ".then(function(k){if(k.err=='tx'){busy=0;"
                "m.textContent='TX — прогон остановлен до RX (проверьте ON)';st();return}"
                "if(!k.ok)e++;i++;setTimeout(nx,200)})"
                ".catch(function(){e++;i++;setTimeout(nx,200)})},700)})"
                ".catch(function(){e++;i++;setTimeout(nx,200)})})()}"
                "function swp(){swpR(0,32)}"
                "function startT(){if(!confirm('ВНИМАНИЕ! Ручной тест отключает штатную логику и может разомкнуть антенну. Трансивер точно не передаёт?'))return;"
                "fetch('/tmode?on=1').then(function(r){return r.json()})"
                ".then(function(j){if(j.ok&&j.t){own=1;st()}"
                "else if(j.err=='tx')m.textContent='TX — вход в тест запрещён до RX';"
                "else m.textContent='не удалось включить тест'})"
                ".catch(function(){m.textContent='ERR — сервер молчит'})}"
                "function quit(){fetch('/tmode?on=0').then(function(){location='/settings'})}"
                "window.addEventListener('pagehide',function(){"
                "if(own)fetch('/tmode?on=0',{keepalive:true}).catch(function(){})});"
                "st();"
                "</script></body></html>"));
    }
