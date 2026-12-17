'use strict';

const protocol = require('./protocol.cjs');
const { ActionError } = require('./errors.cjs');
const { runAction } = require('./runner.cjs');

module.exports = {
  ...protocol,
  ActionError,
  runAction,
};
