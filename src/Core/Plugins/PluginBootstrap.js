
(function(host,apiVersion) {
    let callbacks=Object.create(null),subscriptions=Object.create(null),serial=0,pages=Object.create(null),components=Object.create(null),views=Object.create(null),actions=Object.create(null),activeActions=Object.create(null),guard='',currentView='',ctx=null;
    function scoped(token,fn,args,view) {let previous=guard,previousView=currentView;guard=token;currentView=view||'';try{return fn.apply(undefined,args);}finally{guard=previous;currentView=previousView;}}
    function request(method,args,callback,retain) {
        args=args||{};if(guard)args._guard=guard;
        let id=host.send(method,JSON.stringify(args,function(key,value){
            if(typeof value==='function'||typeof value==='symbol'||typeof value==='undefined'||(typeof value==='number'&&!isFinite(value)))throw new Error('Only finite JSON-compatible values are accepted');
            return value;
        }));
        if(!id)throw new Error('Request rejected: plugin stopped or resource limit exceeded');
        callbacks[id]={fn:typeof callback==='function'?callback:function(e){if(e&&method!=='log')ctx.log.error(e.code+': '+e.message);},retain:!!retain,guard:guard,view:args.instanceId||currentView};
        return {dispose:function(){delete callbacks[id];host.cancel(id);},cancel:function(){delete callbacks[id];host.cancel(id);}};
    }
    function viewRequest(view,method,args,cb) {if(!view.active)throw new Error('View destroyed');args=args||{};args.instanceId=view.instanceId;return request('ui.'+method,args,cb);}
    function runLifecycle(item,operation,callback) {
        let done=false,version=item.view.dirtyVersion;
        function finish(error){if(done)return;done=true;if(!error&&version===item.view.dirtyVersion)item.view.setDirty(false);if(callback)callback(error||null);}
        if(typeof item.controller[operation]!=='function'){finish({code:'NOT_SUPPORTED',message:'Page has no '+operation+' handler'});return;}
        try{item.controller[operation](finish);}catch(e){finish({code:'PLUGIN_ERROR',message:String(e)});}
    }
    function makeView(event) {
        let v={instanceId:event.instanceId,kind:event.kind,contributionId:event.contributionId,componentInstance:event.componentInstance,initialSettings:event.settings,active:true,dirtyVersion:0};
        v.get=function(object,property,cb){return viewRequest(v,'get',{object:object,property:property},cb);};
        v.set=function(object,properties,cb){return viewRequest(v,'set',{object:object,properties:properties},cb);};
        v.create=function(parent,type,name,cb){return viewRequest(v,'create',{object:parent,'class':type,name:name},cb);};
        v.remove=function(object,cb){return viewRequest(v,'remove',{object:object},cb);};
        v.insert=function(layout,child,options,cb){let args=Object.assign({},options||{},{object:layout,child:child});return viewRequest(v,'insert',args,cb);};
        v.invoke=function(object,operation,args,cb){return viewRequest(v,'invoke',{object:object,operation:operation,arguments:args||{}},cb);};
        v.setDirty=function(value,cb){if(value)v.dirtyVersion++;return viewRequest(v,'setDirty',{value:!!value},cb);};
        v.setAvailable=function(value,cb){return viewRequest(v,'setAvailable',{value:!!value},cb);};
        v.config={read:function(cb){return viewRequest(v,'config.read',{},cb);},commit:function(revision,value,cb){return viewRequest(v,'config.commit',{expectedRevision:revision,value:value},cb);}};
        v.on=function(object,signal,fn){
            if(typeof fn!=='function')throw new Error('Signal handler required');
            let key=object+'/'+signal,id=String(++serial),item=views[v.instanceId];
            if(!item.signals[key]){item.signals[key]=Object.create(null);viewRequest(v,'subscribe',{object:object,signal:signal});}
            item.signals[key][id]=fn;
            return {dispose:function(){if(!v.active)return;let handlers=item.signals[key];if(!handlers)return;delete handlers[id];if(!Object.keys(handlers).length){delete item.signals[key];viewRequest(v,'unsubscribe',{object:object,signal:signal});}}};
        };
        v.save=function(cb){runLifecycle(views[v.instanceId],'save',cb);};
        v.discard=function(cb){runLifecycle(views[v.instanceId],'discard',cb);};
        return v;
    }
    let ui={
        registerPage:function(id,factory){if(pages[id]||typeof factory!=='function')throw new Error('Page factory required or duplicate registration');pages[id]=factory;return request('ui.registerPage',{id:id},function(e){if(e)throw new Error(e.message);});},
        registerComponent:function(id,controller){if(components[id]||!controller||typeof controller.create!=='function')throw new Error('Component create factory required or duplicate registration');components[id]=controller;return request('ui.registerComponent',{id:id,hasSettings:typeof controller.createSettings==='function'},function(e){if(e)throw new Error(e.message);});},
        openPage:function(id,cb){return request('ui.openPage',{id:id},cb);},
        catalog:function(cb){return request('ui.catalog',{},cb);}
    };
    ctx={
        apiVersion:apiVersion,
        courses:{getSnapshot:function(cb){return request('courses.getSnapshot',{},cb);}},
        profiles:{getCurrent:function(cb){return request('profiles.getCurrent',{},cb);},applyChanges:function(args,cb){return request('profiles.applyChanges',args,cb);}},
        settings:{get:function(cb){return request('settings.get',{},cb);},update:function(args,cb){return request('settings.update',args,cb);},
            getConfig:function(scope,cb){return request('settings.getConfig',{scope:scope},cb);},
            updateConfig:function(args,cb){return request('settings.updateConfig',args,cb);},
            manage:function(args,cb){return request('settings.manage',args,cb);}},
        storage:{get:function(key,cb){return request('storage.get',{key:key},cb);},set:function(key,value,cb){return request('storage.set',{key:key,value:value},cb);},remove:function(key,cb){return request('storage.remove',{key:key},cb);}},
        config:{read:function(key,cb){return request('storage.read',{key:key},cb);},commit:function(key,revision,value,cb){return request('storage.commit',{key:key,expectedRevision:revision,value:value},cb);}},
        timers:{after:function(ms,fn){return request('timer.after',{ms:ms},function(e){if(!e)fn();});},every:function(ms,fn){return request('timer.every',{ms:ms},function(e){if(!e)fn();},true);}},
        http:{request:function(options,cb){return request('http.request',options,cb);}},
        audio:{
            play:function(options,cb){return request('audio.play',options,cb);},
            speak:function(options,cb){return request('audio.speak',options,cb);},
            stop:function(cb){return request('audio.stop',{},cb);},
            getSounds:function(cb){return request('audio.getSounds',{},cb);},
            getVoices:function(cb){return request('audio.getVoices',{},cb);},
            getState:function(cb){return request('audio.getState',{},cb);}
        },
        notifications:{show:function(options,cb){return request('notifications.show',options,cb);}},
        actions:{register:function(id,handler){if(actions[id]||typeof handler!=='function')throw new Error('Action handler required or duplicate registration');actions[id]=handler;return request('actions.register',{id:id},function(e){if(e)throw new Error(e.message);});},invoke:function(id,args,cb){return request('actions.invoke',{id:id,arguments:args},cb);}},
        log:{},ui:ui,
        events:{on:function(name,fn){let id=String(++serial);if(typeof fn!=='function')throw new Error('Handler required');subscriptions[id]={name:name,fn:fn,view:currentView};request('events.subscribe',{name:name});return {dispose:function(){delete subscriptions[id];}};}}
    };
    ['debug','info','warn','error'].forEach(function(level){ctx.log[level]=function(message){request('log',{level:level,message:String(message)});};});
    const factories=Object.create(null), buttons=Object.create(null);
    function makeWindow(event) {
        const key=event.instanceId;
        const w={instanceId:key,contributionId:event.contributionId};
        function invoke(op,args,cb) {
            if (!views[key]) throw new Error('Window destroyed');
            args.key=key;
            return request('window.'+op,args,cb);
        }
        ['show','hide','close','destroy','minimize','maximize','fullscreen','restore','raise','lower','activate'].forEach(function(op) {
            w[op]=function(cb){return invoke(op,{},cb);};
        });
        w.get=function(property,cb){return invoke('get',{property:property},cb);};
        w.set=function(properties,cb){return invoke('set',{properties:properties},cb);};
        w.move=function(x,y,cb){return w.set({x:x,y:y},cb);};
        w.resize=function(width,height,cb){return w.set({width:width,height:height},cb);};
        w.setGeometry=function(rect,cb){return w.set({geometry:rect},cb);};
        w.center=function(screen,cb){
            if(typeof screen==='function'){cb=screen;screen='';}
            return invoke('center',{screen:screen||''},cb);
        };
        w.on=function(name,fn){
            if(typeof fn!=='function'||!views[key])throw new Error('Invalid window handler');
            const handlers=views[key].windowHandlers;
            const bucket=handlers[name]||(handlers[name]=Object.create(null)),id=String(++serial);
            bucket[id]=fn;
            return {dispose:function(){delete bucket[id];}};
        };
        return w;
    }
    function toWindow(key){return views[key]&&views[key].window;}
    function result(cb,convert){
        return function(e,value){
            if(typeof cb==='function')cb(e,e?null:convert(value));
            else if(e)ctx.log.error(e.code+': '+e.message);
        };
    }
    if(apiVersion===3){
        ui.registerWindow=function(id,factory){
            if(factories[id]||typeof factory!=='function')throw new Error('Window factory required or duplicate registration');
            factories[id]=factory;
            return request('window.register',{id:id},function(e){if(e)throw new Error(e.message);});
        };
        ui.openWindow=function(id,options,cb){
            if(typeof options==='function'){cb=options;options={};}
            return request('window.open',{id:id,options:options||{}},result(cb,toWindow));
        };
        ui.createWindow=function(options,factory,cb){
            if(typeof factory!=='function')throw new Error('Window factory required');
            const id='@'+(++serial);
            factories[id]=factory;
            try {
                return request('window.create',{id:id,options:options},function(e,value){
                    delete factories[id];result(cb,toWindow)(e,value);
                });
            } catch(e){delete factories[id];throw e;}
        };
        ui.getWindow=function(key,cb){return request('window.lookup',{key:key},result(cb,toWindow));};
        ui.getWindows=function(cb){return request('window.list',{},result(cb,function(keys){return keys.map(toWindow);}));};
        ui.closeAllWindows=function(cb){return request('window.closeAll',{},cb);};
        ui.getScreens=function(cb){return request('window.screens',{},cb);};
        ui.windowCatalog=function(cb){return request('window.catalog',{},cb);};
        ctx.quickPanel={
            registerButton:function(id,fn){
                if(typeof fn!=='function'||buttons[id])throw new Error('Button callback required or duplicate registration');
                buttons[id]=fn;
                return request('panel.registerButton',{id:id},function(e){if(e)throw new Error(e.message);});
            },
            addButton:function(button,fn,cb){
                const id=button.id;
                const handler=button.type==='callback'&&typeof fn==='function';
                if(!handler && typeof fn==='function')cb=fn;
                return request('panel.addButton',{id:button.id,button:button,handler:handler},function(e){
                    if(!e&&handler)buttons[id]=fn;
                    result(cb,Boolean)(e,!e);
                });
            },
            updateButton:function(id,properties,cb){return request('panel.updateButton',{id:id,properties:properties},cb);},
            removeButton:function(id,cb){return request('panel.removeButton',{id:id},function(e){
                if(!e)delete buttons[id];result(cb,Boolean)(e,!e);
            });},
            getButtons:function(cb){return request('panel.getButtons',{},cb);},
            show:function(cb){return request('panel.show',{},cb);},
            hide:function(cb){return request('panel.hide',{},cb);}
        };
    }
    function dispatch(name,event) {
        if(name==='panel.clicked'){
            if(buttons[event.id])scoped('',buttons[event.id],[event],'');
            return;
        }
        if(name==='window.event'){
            const item=views[event.instanceId];
            if(item&&item.windowHandlers){
                const bucket=item.windowHandlers[event.name]||{};
                Object.keys(bucket).forEach(function(id){
                    if(bucket[id])scoped('',bucket[id],[event.value],event.instanceId);
                });
            }
            return;
        }
        if(name==='ui.barrier') {request('ui.barrierReady',{instanceId:event.instanceId,token:event.token},function(){});}
        else if(name==='ui.created') {
            let item={signals:Object.create(null),controller:{},view:null};views[event.instanceId]=item;item.view=makeView(event);
            if(event.kind==='window'){
                item.windowHandlers=Object.create(null);
                item.window=makeWindow(event);
                const factory=factories[event.contributionId];
                if(event.contributionId.charAt(0)==='@')delete factories[event.contributionId];
                item.controller=scoped('',factory,[item.view,item.window],event.instanceId)||{};
                return;
            }
            let factory=event.kind==='page'?pages[event.contributionId]:(components[event.contributionId]||{})[event.kind==='componentSettings'?'createSettings':'create'];
            if(typeof factory!=='function')throw new Error('Missing controller factory: '+event.contributionId+'/'+event.kind);
            item.controller=scoped('',factory,[item.view],event.instanceId)||{};
        } else if(name==='ui.signal') {
            let item=views[event.instanceId],key=event.object+'/'+event.signal;
            if(item&&item.signals[key])Object.keys(item.signals[key]).forEach(function(id){let fn=item.signals[key][id];if(fn)scoped('',fn,event.arguments||[],event.instanceId);});
        } else if(name==='ui.visibility') {
            let item=views[event.instanceId],method=event.visible?'show':'hide';if(item&&typeof item.controller[method]==='function')scoped('',item.controller[method],[],event.instanceId);
        } else if(name==='ui.guard') {
            let item=views[event.instanceId];if(item)scoped(event.token,function(){runLifecycle(item,event.operation,function(error){request('ui.guardComplete',{instanceId:event.instanceId,error:error||null},function(){});});},[],event.instanceId);
        } else if(name==='ui.destroyed') {
            let item=views[event.instanceId];
            if(item) {
                try {
                    if(typeof item.controller.destroy==='function')scoped('',item.controller.destroy,[],event.instanceId);
                } finally {
                    item.view.active=false;
                    delete views[event.instanceId];
                    Object.keys(callbacks).forEach(function(id){if(callbacks[id].view===event.instanceId){delete callbacks[id];host.cancel(id);}});
                    Object.keys(subscriptions).forEach(function(id){if(subscriptions[id].view===event.instanceId)delete subscriptions[id];});
                }
            }
        } else if(name==='actions.invoke') {
            let canceled=false,done=false,listeners=[],handler=actions[event.actionId];
            let call={requestId:event.requestId,origin:event.origin,isCanceled:function(){return canceled;},onCancel:function(fn){listeners.push(fn);}};
            activeActions[event.requestId]=function(){canceled=true;listeners.forEach(function(fn){fn();});delete activeActions[event.requestId];};
            function complete(error,result){if(done||canceled)return;done=true;delete activeActions[event.requestId];request('actions.complete',{requestId:event.requestId,error:error||null,result:typeof result==='undefined'?null:result},function(){});}
            try{if(!handler)throw new Error('Action not registered');handler(event.arguments,complete,call);}catch(e){complete({code:'PLUGIN_ERROR',message:String(e)},null);}
        } else if(name==='actions.cancel') {if(activeActions[event.requestId])activeActions[event.requestId]();}
        Object.keys(subscriptions).forEach(function(id){let item=subscriptions[id];if(item&&item.name===name&&(!item.view||views[item.view]))scoped('',item.fn,[event],item.view);});
    }
    return {context:ctx,
        complete:function(id,error,result){let item=callbacks[id];if(!item)return;if(!item.retain)delete callbacks[id];if(!item.view||views[item.view])scoped(item.guard,item.fn,[error,result],item.view);},
        dispatch:dispatch,
        invoke:function(fn,args){try{let result=fn.apply(undefined,args);if(result&&typeof result.then==='function')throw new Error('Async callbacks/lifecycle are not supported');return JSON.stringify({ok:true});}catch(e){return JSON.stringify({ok:false,message:String(e),stack:e&&String(e.stack||'')});}}
    };
})
