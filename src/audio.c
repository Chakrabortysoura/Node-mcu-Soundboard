//
// Created by souranil on 7/22/25.
//
#define _GNU_SOURCE

#include "audio.h"
#include <errno.h>
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include "logging_str.h"

typedef struct {  // A struct to hold the various streamcodectx for each tracks
  int nb_streams; // Number of streams for i th indexed file
  AVCodecContext *
      *streamctx; // array of codectx for this particular file's streams
} StreamContext;

AVPacket *datapacket; // Package level datapacket to use when demuxign a
                      // particular trackcontext_buffer[track_number-1].
AVFrame *dataframein,
    *dataframeout; // Package level dataframe to use when decoding from
                   // previously obtained data packets.
AVFormatContext **trackcontext_buffer; // Package level buffer to hold the
                                       // context data of all the audio files.
StreamContext
    *track_stream_ctx_buffer; // Package buffer for struct type streamcontext to
                              // hold all the AVCodecContext for all the track
                              // that are mapped.
SwrContext *resampler; // Context containing all the necessary AVOptions for
                       // resampling og audio frame data to our desired standard

int8_t init_av_objects(const int total_track_number) {
  /*
   * Initializes the objects needed for audio demuxing and playback. This
   * function returns 0 if successfull or exits with the proper error message.
   */
  if ((trackcontext_buffer =
           calloc(total_track_number, sizeof(AVFormatContext *))) == NULL) {
    fprintf(stderr,
            "%sUnable to allocate av context buffer for all the files\n",
            ERROR_LOG_STR);
    return -1;
  }
  if ((dataframein = av_frame_alloc()) == NULL) {
    fprintf(stderr, "%sUnable to allocate av frame\n", ERROR_LOG_STR);
    free(trackcontext_buffer);
    return -1;
  }
  if ((dataframeout = av_frame_alloc()) == NULL) {
    fprintf(stderr, "%sUnable to allocate av frame\n", ERROR_LOG_STR);
    av_frame_free(&dataframein);
    free(trackcontext_buffer);
    return -1;
  }
  if ((datapacket = av_packet_alloc()) == NULL) {
    fprintf(stderr, "%sUnable to allocate av packet\n", ERROR_LOG_STR);
    av_frame_free(&dataframein);
    av_frame_free(&dataframeout);
    free(trackcontext_buffer);
    return -1;
  }
  if ((resampler = swr_alloc()) == NULL) {
    fprintf(stderr, "%sFailed to initialized the ffmpeg resampler object\n",
            ERROR_LOG_STR);
    av_frame_free(&dataframein);
    av_frame_free(&dataframeout);
    av_packet_free(&datapacket);
    free(trackcontext_buffer);
    return -1;
  }
  if ((track_stream_ctx_buffer =
           calloc(total_track_number, sizeof(StreamContext))) == NULL) {
    fprintf(stderr, "%sUnable to allocate trackcontext buffer\n",
            ERROR_LOG_STR);
    av_frame_free(&dataframein);
    av_frame_free(&dataframeout);
    av_packet_free(&datapacket);
    free(trackcontext_buffer);
    swr_free(&resampler);
    return -1;
  }
  return 0;
}

void deinit_av_objects(const int total_track_number) {
  // Cleanup all the allocated objects before exiting the program
  av_frame_free(&dataframein);
  av_frame_free(&dataframeout);
  av_packet_free(&datapacket);
  for (int i = 0; i < total_track_number; i++) {
    avformat_close_input(&trackcontext_buffer[i]);
    for (int j = 0; j < track_stream_ctx_buffer[i].nb_streams; j++) {
      avcodec_free_context(track_stream_ctx_buffer[i].streamctx + j);
    }
    free(track_stream_ctx_buffer[i].streamctx);
  }
  swr_free(&resampler);
  free(trackcontext_buffer);
  free(track_stream_ctx_buffer);
}

int read_audio_file_header(const int track_number, const char *track_path) {
  /*
   * Wrapper function to guess the audio format for the designated track(from
   * the track number given) and read and allocate AVFormatContext for it and
   * inspect the audio file stream info. Returns 0 on success and -1 for any
   * error. Errors are logged with stderr.
   */
  int ret = 0;
  if ((trackcontext_buffer[track_number - 1] = avformat_alloc_context()) ==
      NULL) {
    fprintf(stderr,
            "%sAVFormat context allocation failed for track number: %d\n",
            ERROR_LOG_STR, track_number);
    return -1;
  }

  ret = avformat_open_input(&trackcontext_buffer[track_number - 1], track_path,
                            NULL, NULL);
  if (ret < 0) {
    fprintf(stderr,
            "%sError when trying to open the audio file: %s. Error: %s\n",
            ERROR_LOG_STR, track_path, av_err2str(ret));
    return -1;
  }
  ret = avformat_find_stream_info(trackcontext_buffer[track_number - 1], NULL);
  if (ret < 0) {
    fprintf(stderr,
            "%sError inspecting stream information for the audio trcak: %s. "
            "Error:%s\n",
            ERROR_LOG_STR, track_path, av_err2str(ret));
    return -1;
  }
  // av_dump_format(trackcontext_buffer[track_number-1], -1, NULL, 0);
  return 0;
}

int get_avcodec_decoder(const int track_number) {
  /*
   * This function reads the AVFormatContext object for the correspoding file
   * and tries to find the decoder for the streams. If succesfull returns 0,
   * otherwise -1. The resultant decoders for the streams are stored in the
   * StreamContext buffer at package level along with the number of streams for
   * each of the audio files.
   */
  const int nb = trackcontext_buffer[track_number - 1]
                     ->nb_streams; // number of streams in the file
  track_stream_ctx_buffer[track_number - 1].nb_streams = nb;
  if ((track_stream_ctx_buffer[track_number - 1].streamctx =
           calloc(nb, sizeof(AVCodecContext *))) == NULL) {
    fprintf(stderr,
            "%sError allocating AVCodecContext buffer array for the file: %d\n",
            ERROR_LOG_STR, track_number);
    return -1;
  }
  for (int i = 0; i < nb; i++) {
    if ((track_stream_ctx_buffer[track_number - 1].streamctx[i] =
             avcodec_alloc_context3(NULL)) == NULL) {
      fprintf(stderr,
              "%sInternal error allocating AVCodecContext object for the %d "
              "stream for audio file: %d",
              ERROR_LOG_STR, i, track_number);
      return -1;
    }
    int ret =
        avcodec_open2(track_stream_ctx_buffer[track_number - 1].streamctx[i],
                      avcodec_find_decoder(trackcontext_buffer[track_number - 1]
                                               ->streams[i]
                                               ->codecpar->codec_id),
                      NULL);
    if (ret != 0) {
      fprintf(stderr,
              "%sError finding the decoder for stream no:%d in track "
              "no:%d.Error: %s\n",
              ERROR_LOG_STR, i, track_number, av_err2str(ret));
      return -1;
    }
  }
  return 0;
}

int configure_resampler(const int track_number) {
  /*
   * This function configures the SwrContext object with the properties of the
   * input audio file. The target format remains the same regardless to maintain
   * compatibility with pipewire pw_buffer configurations at the time of
   * initialization. This function assumes that a valid AVFrame has been decoded
   * from the audio stream in datapacketin.
   */

  int ret = 0;
  ret |=
      av_opt_set_int(resampler, "in_sample_rate", dataframein->sample_rate, 0);
  ret |= av_opt_set_int(resampler, "out_sample_rate", 44100, 0);
  ret |=
      av_opt_set_chlayout(resampler, "in_chlayout", &dataframein->ch_layout, 0);
  ret |= av_opt_set_chlayout(resampler, "out_chlayout",
                             &(AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO, 0);
  ret |=
      av_opt_set_sample_fmt(resampler, "in_sample_fmt", dataframein->format, 0);
  ret |=
      av_opt_set_sample_fmt(resampler, "out_sample_fmt", AV_SAMPLE_FMT_FLT, 0);
  if (ret != 0) {
    fprintf(stderr,
            "%sFailed to configure the resampler parameters. Error: %s\n",
            ERROR_LOG_STR, av_err2str(ret));
    return -1;
  }
  // Initialize the resampler for use in play function
  ret = swr_init(resampler);
  if (ret != 0) {
    fprintf(
        stderr,
        "%sError when initializing the resampler. Track number: %d. Error:%s\n",
        ERROR_LOG_STR, track_number, av_err2str(ret));
    return -1;
  }
  return 0;
}

void write_to_pipe(const int pipe_write_fd) {
  /*
   * This function when called reads all the data from the dataframeout and send
   * that data to the pipe with the pipe_read_fd. As the pipe is configure with
   * nonblocking flag enabled we need to wait until all the data can be
   * successfully written.
   */
  uint32_t data_size = av_samples_get_buffer_size(
      0, dataframeout->ch_layout.nb_channels, dataframeout->nb_samples,
      dataframeout->format, 0);

  uint8_t *data_ptr = dataframeout->data[0];
  uint32_t remaining = data_size;

  while (remaining > 0) {
    ssize_t ret = write(pipe_write_fd, data_ptr, remaining);
    if (ret > 0) {
      data_ptr += ret;
      remaining -= ret;
    } else if (errno != EAGAIN) {
      // The retor is not due to the pipe having less capacity
      fprintf(stderr,
              "%sBreaking the loop for error in the pipeline.Error: %s\n",
              ERROR_LOG_STR, strerror(errno));
      break;
    }
  }
}

bool is_current_input_changed(const int8_t previnput, PlayInput *currentinput) {
  pthread_mutex_lock(&currentinput->track_input_mutex);
  bool result = previnput == currentinput->track_number ? false : true;
  pthread_mutex_unlock(&currentinput->track_input_mutex);
  return result;
}

void *play(void *args) {
  /*
   * This function expects pointer to a PlayInput struct which will contain the
   * neccessary details for input mapping.
   */
  PlayInput *inputs = (PlayInput *)args;
  int ret = 0; // Used to store all the function call return values later on

  pthread_mutex_lock(
      &inputs->track_input_mutex); // Reading the track input number from the
                                   // shared playinput struct
  const int8_t track_number = inputs->track_number;
  pthread_mutex_unlock(&inputs->track_input_mutex);

  if (track_number <= 0 ||
      track_number >
          inputs->config
              ->total_number_of_inputs) { // If the given input is out of the
                                          // valid range of inputs
    fprintf(stderr, "%sThe given input is outside the predefined inputs.\n",
            ERROR_LOG_STR);
    inputs->result = -1;
    return inputs;
  }
  fprintf(stderr, "%sInput track number received: %d\n", INFO_LOG_STR,
          track_number);

  pthread_mutex_lock(&inputs->config->config_map_lock);
  // Check if there is any audio file path mapped to the current input number.
  if (inputs->config->audio_mapping_arr[track_number - 1] == nullptr) {
    pthread_mutex_unlock(&inputs->config->config_map_lock);
    fprintf(stderr,
            "%sAudio filepath is not mapped in the config for input: %d\n",
            ERROR_LOG_STR, track_number);
    inputs->result = -1;
    return inputs;
  }
  char *target_track_path =
      strdup(inputs->config->audio_mapping_arr[track_number - 1]->str);
  const bool is_config_changed =
      inputs->config->is_audio_map_changed[track_number - 1];
  pthread_mutex_unlock(&inputs->config->config_map_lock);
  if (target_track_path == nullptr) {
    fprintf(
        stderr,
        "%sFailed to copy the mapped filename from config data. Error: %s\n",
        ERROR_LOG_STR, strerror(errno));
    goto closing;
  }

  pthread_mutex_lock(
      &inputs->state_var_mutex); // Setting the thread state to running with the
                                 // shared variable
  inputs->is_running = true;
  pthread_mutex_unlock(&inputs->state_var_mutex);

  if (is_current_input_changed(track_number, inputs)) {
    goto closing;
  }

  if (trackcontext_buffer[track_number - 1] == nullptr ||
      is_config_changed) { // Either we haven't read the target audio file once
                           // or the audio mapping config data has changed.
    if (read_audio_file_header(track_number, target_track_path) != 0) {
      fprintf(stderr,
              "%sAborting the play function. Error in reading audio file "
              "header data.\n",
              ERROR_LOG_STR);
      inputs->result = -1;
      pthread_mutex_lock(&inputs->state_var_mutex);
      inputs->is_running = false;
      pthread_mutex_unlock(&inputs->state_var_mutex);
      return inputs;
    }
    pthread_mutex_lock(&inputs->config->config_map_lock);
    inputs->config->is_audio_map_changed[track_number - 1] =
        false; // The newly edited config map has been read once
    pthread_mutex_unlock(&inputs->config->config_map_lock);
  } else { // setting the AvFormatContext object to point to the first frame.
           // This is important if we had previously read some frames from the
           // audio file
    av_seek_frame(trackcontext_buffer[track_number - 1], -1, 0,
                  AVSEEK_FLAG_BACKWARD);
  }
  fprintf(stderr, "%sContext data obtained from the file: %s\n", INFO_LOG_STR,
          target_track_path);
  if (is_current_input_changed(track_number, inputs)) {
    goto closing;
  }

  if (track_stream_ctx_buffer[track_number - 1].streamctx ==
      nullptr) { // Either we haven't read the target audio file once or the
                 // audio mapping config data has changed.
    if (get_avcodec_decoder(track_number) != 0) {
      fprintf(stderr,
              "%sAborting the play function. Error in getting the decoders for "
              "the audio file streams.\n",
              ERROR_LOG_STR);
      inputs->result = -1;
      pthread_mutex_lock(&inputs->state_var_mutex);
      inputs->is_running = false;
      pthread_mutex_unlock(&inputs->state_var_mutex);
      return inputs;
    }
  }
  if (is_current_input_changed(track_number, inputs)) {
    goto closing;
  }

  fprintf(stderr, "%sStarting to decode the streams\n", INFO_LOG_STR);
  while (true) {
    ret = av_read_frame(trackcontext_buffer[track_number - 1], datapacket);
    if (ret == AVERROR_EOF) { // Handle the last demuxing error that happened at
                              // the time of while loop end
      // fprintf(stderr, "End of File reached: %s. Completed decoding of the
      // whole File.\n", target_track_path);
      ret = 0;
      goto closing;
    } else if (ret != 0) {
      fprintf(stderr,
              "%sSome unknwon error while reading packets from the file: %s\n, "
              "retor code: %d\n",
              ERROR_LOG_STR, target_track_path, ret);
      ret = -1;
      goto closing;
    }
    if (is_current_input_changed(track_number, inputs)) {
      goto closing;
    }

    if (trackcontext_buffer[track_number - 1]
            ->streams[datapacket->stream_index]
            ->codecpar->codec_type == AVMEDIA_TYPE_AUDIO) {
      ret = avcodec_send_packet(track_stream_ctx_buffer[track_number - 1]
                                    .streamctx[datapacket->stream_index],
                                datapacket);
      if (ret != 0) {
        fprintf(stderr,
                "%sError occured while trying to feed the decoder "
                "datapackets.Error: %s\n",
                ERROR_LOG_STR, av_err2str(ret));
        av_packet_unref(datapacket); // clean the packet after use
        ret = -1;
        goto closing;
      }
      while (true) {
        ret = avcodec_receive_frame(
            track_stream_ctx_buffer[track_number - 1]
                .streamctx[datapacket->stream_index],
            dataframein); // Retrieve a frame from the decoder that was feeded
                          // previously. This continues until there is an error
                          // in the avcodec_receive frame return method
        if (ret == AVERROR(EAGAIN) || ret == AVERROR_EOF) {
          break;
        } else if (ret != 0) { // EINVAL cannot happen but still excluded just
                               // for debugging purposes.
          fprintf(
              stderr,
              "%sError while receiving frames from the decoder. retor :%d\n",
              ERROR_LOG_STR, ret);
          avcodec_flush_buffers(track_stream_ctx_buffer[track_number - 1]
                                    .streamctx[datapacket->stream_index]);
          av_packet_unref(datapacket); // clean the packet after use
          ret = -1;
          goto closing;
        }

        /*
         * If the swr resampler is starting not configured, configure it and
         * initialize the resampler. This reconfiguration is done with the
         * configure_resampler() helper function.
         */
        if (!swr_is_initialized(resampler) &&
            configure_resampler(track_number) != 0) {
          fprintf(
              stderr,
              "%sCould not configure the resampler exiting play function.\n",
              ERROR_LOG_STR);
          av_packet_unref(datapacket);
          ret = -1;
          goto closing;
        }

        // Configure the output frame metedata properly
        dataframeout->sample_rate = 44100;
        dataframeout->format = AV_SAMPLE_FMT_FLT;
        dataframeout->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;

        ret = swr_convert_frame(resampler, dataframeout,
                                dataframein); // Resample the incoming audio
                                              // frame to the desired output
        if (ret != 0) {
          if (ret != AVERROR_EOF) {
            fprintf(
                stderr,
                "%sError while converting frames using resampler. Error: %d\n",
                ERROR_LOG_STR, ret); // Error while configuring resampler so
                                     // aborting the process entirely
          }
          ret = -1;
          avcodec_flush_buffers(track_stream_ctx_buffer[track_number - 1]
                                    .streamctx[datapacket->stream_index]);
          av_packet_unref(datapacket);
          av_frame_unref(dataframein);
          av_frame_unref(dataframeout);
          goto closing;
        }

        write_to_pipe(inputs->pipe_write_head);
        av_frame_unref(dataframeout);
        av_frame_unref(dataframein);
      }
      if (is_current_input_changed(track_number, inputs)) {
        goto closing;
      }
    }
    av_packet_unref(datapacket); // clean the packet after use
  }

closing:
  free(target_track_path);
  swr_close(resampler); // Closes the resampler so that it has to be
                        // reinitialized. Necessary for reconfiguring the
                        // swrcontext for use with the next audio file.
  av_frame_unref(dataframeout);
  av_frame_unref(dataframein);
  av_packet_unref(datapacket);
  inputs->result = ret;
  pthread_mutex_lock(&inputs->state_var_mutex);
  inputs->is_running = false;
  pthread_mutex_unlock(&inputs->state_var_mutex);
  return inputs;
}
