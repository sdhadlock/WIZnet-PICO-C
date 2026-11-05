/**
    Copyright (c) 2026 WIZnet Co.,Ltd

    SPDX-License-Identifier: BSD-3-Clause
*/

#ifndef _WEB_PAGE_H_
#define _WEB_PAGE_H_

/* Test page : connects to ws://<host>/ and shows the echoed messages */
#define index_page  "<!DOCTYPE html>"\
                    "<html lang='en'>"\
                    "<head>"\
                        "<meta charset='UTF-8'>"\
                        "<title>WebSocket Echo Example</title>"\
                        "<style>"\
                            "body{font-family:sans-serif;margin:20px}"\
                            "#log{border:1px solid #ccc;height:300px;overflow-y:auto;padding:6px;white-space:pre-wrap;font-family:monospace}"\
                        "</style>"\
                    "</head>"\
                    "<body>"\
                        "<h2>WebSocket Echo Example</h2>"\
                        "<p>Status : <b id='st'>closed</b></p>"\
                        "<button onclick='wsOpen()'>Connect</button> "\
                        "<button onclick='wsClose()'>Disconnect</button>"\
                        "<p><input id='msg' size='40' value='Hello, WIZnet!'> "\
                        "<button onclick='wsSend()'>Send</button></p>"\
                        "<div id='log'></div>"\
                        "<script>"\
                            "var ws=null;"\
                            "function log(t){var l=document.getElementById('log');l.textContent+=t+'\\n';l.scrollTop=l.scrollHeight;}"\
                            "function st(t){document.getElementById('st').textContent=t;}"\
                            "function wsOpen(){"\
                                "if(ws&&ws.readyState<2)return;"\
                                "ws=new WebSocket('ws://'+location.host+'/');"\
                                "st('connecting');"\
                                "ws.onopen=function(){st('open');log('[open]');};"\
                                "ws.onmessage=function(e){log('< '+e.data);};"\
                                "ws.onclose=function(e){st('closed');log('[close] code '+e.code);};"\
                                "ws.onerror=function(){log('[error]');};"\
                            "}"\
                            "function wsClose(){if(ws)ws.close(1000);}"\
                            "function wsSend(){"\
                                "var m=document.getElementById('msg').value;"\
                                "if(ws&&ws.readyState==1){ws.send(m);log('> '+m);}"\
                            "}"\
                            "document.getElementById('msg').addEventListener('keydown',function(e){if(e.key=='Enter')wsSend();});"\
                            "wsOpen();"\
                        "</script>"\
                    "</body>"\
                    "</html>"

#endif /* _WEB_PAGE_H_ */
