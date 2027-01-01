/* 单帧 JSON WebSocket 连接。只分发服务端消息，不实现自动重连或游戏规则。 */
(function (global) {
  'use strict';

  class CowboyConnection {
    constructor(url) {
      this.url = url;
      this.socket = null;
      this.handlers = new Map();
      this.anyHandlers = new Set();
      this.openHandler = null;
      this.closeHandler = null;
      this.errorHandler = null;
    }

    on(type, handler) {
      if (!this.handlers.has(type)) this.handlers.set(type, new Set());
      this.handlers.get(type).add(handler);
      return () => {
        const handlers = this.handlers.get(type);
        if (handlers) handlers.delete(handler);
      };
    }

    onAny(handler) {
      this.anyHandlers.add(handler);
      return () => this.anyHandlers.delete(handler);
    }

    onOpen(handler) { this.openHandler = handler; }
    onClose(handler) { this.closeHandler = handler; }
    onError(handler) { this.errorHandler = handler; }

    get isOpen() {
      return Boolean(this.socket && this.socket.readyState === WebSocket.OPEN);
    }

    connect() {
      if (this.socket && this.socket.readyState <= WebSocket.OPEN) return true;

      let socket;
      try {
        socket = new WebSocket(this.url);
      } catch (error) {
        if (this.errorHandler) this.errorHandler(error);
        return false;
      }
      this.socket = socket;

      socket.addEventListener('open', () => {
        if (this.socket !== socket) return;
        if (this.openHandler) this.openHandler();
      });

      socket.addEventListener('message', (event) => {
        if (this.socket !== socket) return;
        let message;
        try { message = JSON.parse(event.data); } catch (_) { return; }
        if (!message || typeof message.type !== 'string') return;

        const handlers = this.handlers.get(message.type);
        if (handlers) Array.from(handlers).forEach((handler) => handler(message));
        Array.from(this.anyHandlers).forEach((handler) => handler(message));
      });

      socket.addEventListener('error', (event) => {
        if (this.socket !== socket) return;
        if (this.errorHandler) this.errorHandler(event);
      });

      socket.addEventListener('close', (event) => {
        if (this.socket !== socket) return;
        this.socket = null;
        if (this.closeHandler) this.closeHandler({ code: event.code, reason: event.reason });
      });
      return true;
    }

    send(type, fields = {}) {
      if (!this.isOpen) return false;
      try {
        this.socket.send(JSON.stringify({ ...fields, type }));
        return true;
      } catch (_) {
        return false;
      }
    }

    close() {
      if (this.socket && this.socket.readyState <= WebSocket.OPEN) this.socket.close();
    }
  }

  global.CowboyConnection = CowboyConnection;
})(window);
