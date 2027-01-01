import {createEngine} from './engine.mjs';

try {
  const run = await createEngine();
  self.onmessage = ({data: {id, job}}) => {
    try {
      self.postMessage({id, result: run(job)});
    } catch (error) {
      self.postMessage({id, error: error.message});
    }
  };
  self.postMessage({ready: true});
} catch (error) {
  self.postMessage({error: error.message});
}
