'use strict';

class ActionError extends Error {
  constructor(code) {
    super(code);
    this.name = 'ActionError';
    this.code = code;
  }
}

module.exports = { ActionError };
