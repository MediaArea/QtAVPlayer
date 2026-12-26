/*********************************************************
 * Copyright (C) 2021, Val Doroshchuk <valbok@gmail.com> *
 *                                                       *
 * This file is part of QtAVPlayer.                      *
 * Free Qt Media Player based on FFmpeg.                 *
 *********************************************************/

#include "qavfilters_p.h"
#include "qavvideofilter_p.h"
#include "qavaudiofilter_p.h"
#include <QDebug>
#include <algorithm>

extern "C" {
#include <libavformat/avformat.h>
}

QT_BEGIN_NAMESPACE

static int createFilter(
    int index,
    const QString &filterDesc,
    const QAVFrame &videoFrame,
    const QAVFrame &audioFrame,
    std::unique_ptr<QAVFilterGraph> &graph,
    std::unique_ptr<QAVFilter> &videoFilter,
    std::unique_ptr<QAVFilter> &audioFilter)
{
    graph.reset(new QAVFilterGraph);
    int ret = graph->parse(filterDesc);
    if (ret < 0) {
        qWarning() << "Could not parse filter desc:" << filterDesc << ret;
        return ret;
    }
    ret = graph->apply(videoFrame);
    if (ret < 0) {
        qWarning() << "Could not create video filters:" << ret;
        return ret;
    }
    ret = graph->apply(audioFrame);
    if (ret < 0) {
        qWarning() << "Could not create audio filters:" << ret;
        return ret;
    }
    ret = graph->config();
    if (ret < 0) {
        qWarning() << "Could not configure filter graph:" << ret;
        return ret;
    }

    videoFilter.reset(
        new QAVVideoFilter(
            videoFrame.stream(),
            QString::number(index),
            graph->videoInputFilters(),
            graph->videoOutputFilters(),
            graph->mutex()));
    audioFilter.reset(
        new QAVAudioFilter(
            audioFrame.stream(),
            QString::number(index),
            graph->audioInputFilters(),
            graph->audioOutputFilters(),
            graph->mutex()));
    return 0;
}

static void readFilter(
    QAVFilter &filter,
    bool first,
    QList<QAVFrame> &filteredFrames)
{
    QAVFrame frame;
    do {
        int ret = filter.read(frame);
        if (ret >= 0 && (!frame.filterName().isEmpty() || first))
            filteredFrames.append(frame);
    } while (!filter.isEmpty());
}

int QAVFilters::createFilters(
    const QList<QString> &filterDescs,
    const QAVFrame &frame,
    const QAVStream &videoStream,
    const QAVStream &audioStream)
{
    QMutexLocker locker(&m_mutex);
    m_videoFilters.clear();
    m_audioFilters.clear();
    m_filterGraphs.clear();
    m_videoStreamFilters = {};
    m_audioStreamFilters = {};
    StreamFilters videoStreamFilters;
    StreamFilters audioStreamFilters;
    for (int i = 0; i < filterDescs.size(); ++i) {
        const auto & filterDesc = filterDescs[i];
        std::unique_ptr<QAVFilterGraph> graph;
        if (!filterDesc.isEmpty()) {
            QAVFrame videoFrame;
            QAVFrame audioFrame;
            videoFrame.setStream(videoStream);
            audioFrame.setStream(audioStream);
            auto stream = frame.stream().stream();
            if (stream) {
                switch (stream->codecpar->codec_type) {
                case AVMEDIA_TYPE_VIDEO:
                    videoFrame = frame;
                    break;
                case AVMEDIA_TYPE_AUDIO:
                    audioFrame = frame;
                    break;
                default:
                    qWarning() << "Unsupported codec type:" << stream->codecpar->codec_type;
                    return AVERROR(ENOTSUP);
                }
            }
            std::unique_ptr<QAVFilter> videoFilter;
            std::unique_ptr<QAVFilter> audioFilter;
            int ret = createFilter(i, filterDesc, videoFrame, audioFrame, graph, videoFilter, audioFilter);
            if (ret < 0)
                return ret;
            m_videoFilters.push_back(std::move(videoFilter));
            m_audioFilters.push_back(std::move(audioFilter));

            auto videoInput = graph->videoInputFilters();
            auto videoOutput = graph->videoOutputFilters();
            auto audioInput = graph->audioInputFilters();
            auto audioOutput = graph->audioOutputFilters();
            // A graph which handles one media type is created for each stream of this media type,
            // except if one of its inputs is bound to a stream
            const bool hasVideo = !videoInput.isEmpty() || !videoOutput.isEmpty();
            const bool hasAudio = !audioInput.isEmpty() || !audioOutput.isEmpty();
            const auto isBound = [](const QAVInOutFilter &filter) { return filter.stream() >= 0; };
            const bool bound = std::any_of(videoInput.cbegin(), videoInput.cend(), isBound)
                || std::any_of(audioInput.cbegin(), audioInput.cend(), isBound);
            videoStreamFilters.stream = videoFrame.stream();
            videoStreamFilters.separate.push_back(hasVideo && !hasAudio && !bound);
            audioStreamFilters.stream = audioFrame.stream();
            audioStreamFilters.separate.push_back(hasAudio && !hasVideo && !bound);
            qDebug() << __FUNCTION__ << ":" << filterDesc
                << "video[ input:" << videoInput.size() << "-> output:" << videoOutput.size() << "]"
                << "audio[ input:" << audioInput.size() << "-> output:" << audioOutput.size() << "]";
        }

        m_filterGraphs.push_back(std::move(graph));
    }

    m_filterDescs = filterDescs;
    m_videoStreamFilters = std::move(videoStreamFilters);
    m_audioStreamFilters = std::move(audioStreamFilters);
    return 0;
}

int QAVFilters::createStreamFilters(
    const QAVFrame &frame,
    StreamFilters &streamFilters)
{
    const bool isVideo = &streamFilters == &m_videoStreamFilters;
    std::vector<StreamFilter> filters;
    for (int i = 0; i < m_filterDescs.size(); ++i) {
        const auto & filterDesc = m_filterDescs[i];
        if (filterDesc.isEmpty())
            continue;
        StreamFilter filter;
        if (streamFilters.separate[filters.size()]) {
            filter.graph.reset(new QAVFilterGraph);
            int ret = filter.graph->parse(filterDesc);
            if (ret < 0) {
                qWarning() << "Could not parse filter desc:" << filterDesc << ret;
                return ret;
            }
            ret = filter.graph->apply(frame);
            if (ret < 0) {
                qWarning() << "Could not create filters of stream" << frame.stream().index() << ":" << ret;
                return ret;
            }
            ret = filter.graph->config();
            if (ret < 0) {
                qWarning() << "Could not configure filter graph of stream" << frame.stream().index() << ":" << ret;
                return ret;
            }
            if (isVideo) {
                filter.filter.reset(
                    new QAVVideoFilter(
                        frame.stream(),
                        QString::number(i),
                        filter.graph->videoInputFilters(),
                        filter.graph->videoOutputFilters(),
                        filter.graph->mutex()));
            } else {
                filter.filter.reset(
                    new QAVAudioFilter(
                        frame.stream(),
                        QString::number(i),
                        filter.graph->audioInputFilters(),
                        filter.graph->audioOutputFilters(),
                        filter.graph->mutex()));
            }
        }
        filters.push_back(std::move(filter));
    }

    // The frames which the replaced filters hold are kept
    auto &current = streamFilters.filters[frame.stream().index()];
    for (size_t i = 0; i < current.size(); ++i) {
        if (!current[i].filter)
            continue;
        current[i].filter->flush();
        readFilter(*current[i].filter, i == 0, streamFilters.frames);
    }
    current = std::move(filters);
    return 0;
}

int QAVFilters::replaceFilter(
    size_t graphIndex,
    size_t filterIndex,
    const QAVFrame &frame)
{
    // The other media type keeps the stream which the filters are created with
    QAVFrame videoFrame;
    QAVFrame audioFrame;
    videoFrame.setStream(m_videoStreamFilters.stream);
    audioFrame.setStream(m_audioStreamFilters.stream);
    if (frame.stream().stream()->codecpar->codec_type == AVMEDIA_TYPE_VIDEO)
        videoFrame = frame;
    else
        audioFrame = frame;

    std::unique_ptr<QAVFilterGraph> graph;
    std::unique_ptr<QAVFilter> videoFilter;
    std::unique_ptr<QAVFilter> audioFilter;
    int ret = createFilter(
        int(graphIndex),
        m_filterDescs[int(graphIndex)],
        videoFrame,
        audioFrame,
        graph,
        videoFilter,
        audioFilter);
    if (ret < 0)
        return ret;

    // The frames which the replaced filters hold are kept
    m_videoFilters[filterIndex]->flush();
    m_audioFilters[filterIndex]->flush();
    readFilter(*m_videoFilters[filterIndex], filterIndex == 0, m_videoStreamFilters.frames);
    readFilter(*m_audioFilters[filterIndex], filterIndex == 0, m_audioStreamFilters.frames);

    m_videoFilters[filterIndex] = std::move(videoFilter);
    m_audioFilters[filterIndex] = std::move(audioFilter);
    m_filterGraphs[graphIndex] = std::move(graph);
    return 0;
}

bool QAVFilters::supports(
    const QAVFilterGraph &graph,
    const QAVFrame &frame)
{
    // An input bound to another stream does not get the frame
    const int stream = frame.stream().index();
    const auto accepts = [stream](const QAVInOutFilter &filter) {
        return filter.stream() < 0 || filter.stream() == stream;
    };
    switch (frame.stream().stream()->codecpar->codec_type) {
    case AVMEDIA_TYPE_VIDEO: {
        const auto inputs = graph.videoInputFilters();
        for (const auto &input : inputs) {
            if (accepts(input) && !input.supports(frame))
                return false;
        }
        break;
    }
    case AVMEDIA_TYPE_AUDIO: {
        const auto inputs = graph.audioInputFilters();
        for (const auto &input : inputs) {
            if (accepts(input) && !input.supports(frame))
                return false;
        }
        break;
    }
    default:
        break;
    }
    return true;
}

bool QAVFilters::supports(
    const std::vector<StreamFilter> &filters,
    const QAVFrame &frame)
{
    for (const auto &filter : filters) {
        if (filter.graph && !supports(*filter.graph, frame))
            return false;
    }
    return true;
}

int QAVFilters::writeFrame(
    const QAVFrame &decodedFrame,
    const std::vector<std::unique_ptr<QAVFilter>> &filters,
    StreamFilters &streamFilters)
{
    // Filters of the stream of the frame, created when its first frame comes or when its frames change
    const std::vector<StreamFilter> *others = nullptr;
    if (decodedFrame
        && streamFilters.stream.index() >= 0
        && decodedFrame.stream().index() != streamFilters.stream.index()
        && std::find(streamFilters.separate.begin(), streamFilters.separate.end(), true) != streamFilters.separate.end())
    {
        const int stream = decodedFrame.stream().index();
        auto it = streamFilters.filters.find(stream);
        if (it == streamFilters.filters.end() || !supports(it->second, decodedFrame)) {
            int ret = createStreamFilters(decodedFrame, streamFilters);
            if (ret < 0)
                return ret;
            it = streamFilters.filters.find(stream);
        }
        others = &it->second;
    }

    // A filter which does not support the frame is replaced, not all the filters:
    // the other filters keep their state and the frames which they hold
    if (decodedFrame) {
        size_t filterIndex = 0;
        for (size_t i = 0; i < m_filterGraphs.size() && filterIndex < filters.size(); ++i) {
            if (!m_filterGraphs[i])
                continue;
            const bool ofStream = others && (*others)[filterIndex].filter;
            if (!ofStream && !supports(*m_filterGraphs[i], decodedFrame)) {
                int ret = replaceFilter(i, filterIndex, decodedFrame);
                if (ret < 0)
                    return ret;
            }
            ++filterIndex;
        }
    }

    int ret = 0;
    for (size_t i = 0; i < filters.size() && ret >= 0; ++i) {
        const auto &filter = others && (*others)[i].filter ? (*others)[i].filter : filters[i];
        ret = filter->write(decodedFrame);
    }
    return ret;
}

int QAVFilters::write(
    AVMediaType mediaType,
    const QAVFrame &decodedFrame)
{
    QMutexLocker locker(&m_mutex);
    switch (mediaType) {
    case AVMEDIA_TYPE_VIDEO:
        return writeFrame(decodedFrame, m_videoFilters, m_videoStreamFilters);
    case AVMEDIA_TYPE_AUDIO:
        return writeFrame(decodedFrame, m_audioFilters, m_audioStreamFilters);
    default:
        qWarning() << "Unsupported codec type:" << mediaType;
        break;
    }
    return AVERROR(ENOTSUP);
}

int QAVFilters::readFrames(
    const QAVFrame &decodedFrame,
    const std::vector<std::unique_ptr<QAVFilter>> &filters,
    StreamFilters &streamFilters,
    QList<QAVFrame> &filteredFrames)
{
    if (filters.empty()) {
        if (decodedFrame)
            filteredFrames.append(decodedFrame);
        return 0;
    }

    // Frames of the filters which are replaced
    filteredFrames.append(streamFilters.frames);
    streamFilters.frames.clear();

    // Read all frames from all filters at once
    for (size_t i = 0; i < filters.size(); ++i) {
        readFilter(*filters[i], i == 0, filteredFrames);
        for (const auto &other : streamFilters.filters) {
            if (other.second[i].filter)
                readFilter(*other.second[i].filter, i == 0, filteredFrames);
        }
    }
    return 0;
}

int QAVFilters::read(
    AVMediaType mediaType,
    const QAVFrame &decodedFrame,
    QList<QAVFrame> &filteredFrames)
{
    QMutexLocker locker(&m_mutex);
    switch (mediaType) {
    case AVMEDIA_TYPE_VIDEO:
        return readFrames(decodedFrame, m_videoFilters, m_videoStreamFilters, filteredFrames);
    case AVMEDIA_TYPE_AUDIO:
        return readFrames(decodedFrame, m_audioFilters, m_audioStreamFilters, filteredFrames);
    default:
        qWarning() << "Unsupported codec type:" << mediaType;
        break;
    }
    return AVERROR(ENOTSUP);
}

QList<QString> QAVFilters::filterDescs() const
{
    QMutexLocker locker(&m_mutex);
    return m_filterDescs;
}

bool QAVFilters::filtersEmpty(
    const std::vector<std::unique_ptr<QAVFilter>> &filters,
    const StreamFilters &streamFilters)
{
    for (const auto &filter : filters)
        if (!filter->isEmpty())
            return false;
    for (const auto &other : streamFilters.filters)
        for (const auto &filter : other.second)
            if (filter.filter && !filter.filter->isEmpty())
                return false;
    return true;
}

bool QAVFilters::isEmpty() const
{
    QMutexLocker locker(&m_mutex);
    return filtersEmpty(m_videoFilters, m_videoStreamFilters) && filtersEmpty(m_audioFilters, m_audioStreamFilters);
}

void QAVFilters::flushFilters(
    const std::vector<std::unique_ptr<QAVFilter>> &filters,
    const StreamFilters &streamFilters)
{
    for (const auto &filter: filters)
        filter->flush();
    for (const auto &other : streamFilters.filters)
        for (const auto &filter : other.second)
            if (filter.filter)
                filter.filter->flush();
}

void QAVFilters::flush()
{
    QMutexLocker locker(&m_mutex);
    flushFilters(m_videoFilters, m_videoStreamFilters);
    flushFilters(m_audioFilters, m_audioStreamFilters);
}

void QAVFilters::clear()
{
    QMutexLocker locker(&m_mutex);
    m_videoFilters.clear();
    m_audioFilters.clear();
    m_filterGraphs.clear();
    m_videoStreamFilters = {};
    m_audioStreamFilters = {};
}

QT_END_NAMESPACE
