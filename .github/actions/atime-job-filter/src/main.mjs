import core from './core.cjs';
import action from './action.cjs';
const { runAction } = action;
runAction({ core }).catch(() => {
  try { core.warning('Atime action failed open (ACTION_FAILED).'); } catch {}
  process.exitCode = 0;
});
