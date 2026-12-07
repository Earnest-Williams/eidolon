#ifndef EIDOLON_MODEL_LINK_H
#define EIDOLON_MODEL_LINK_H

enum { GU_MODEL_COMPLETE=26, GU_CAP_MODEL=1024, GU_MODEL_PROMPT_MAX=512,
       GU_MODEL_REPLY_MAX=1024,
       /* Longest wait for one reply: the model.wait_seconds setting, or
          run --model-wait for one launch. */
       GU_MODEL_WAIT_MAX_SECONDS=3600 };

#endif
