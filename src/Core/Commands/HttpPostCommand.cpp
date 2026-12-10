#include "HttpPostCommand.h"

#include <QtCore/QXmlStreamWriter>

HttpPostCommand::HttpPostCommand(QObject* parent)
    : AbstractCommand(parent)
{
}

const QString& HttpPostCommand::getUrl() const
{
    return this->url;
}

const QList<KeyValueModel>& HttpPostCommand::getHttpDataModels() const
{
    return this->models;
}

const QUrlQuery HttpPostCommand::getHttpData() const
{
    QUrlQuery httpData;

    foreach (KeyValueModel model, this->models)
        httpData.addQueryItem(model.getKey(), model.getValue());

    return httpData;
}

bool HttpPostCommand::getTriggerOnNext() const
{
    return this->triggerOnNext;
}

void HttpPostCommand::setUrl(const QString& url)
{
    this->url = url;
    emit urlChanged(this->url);
    emit propertyChanged();
}

void HttpPostCommand::setHttpDataModels(const QList<KeyValueModel>& models)
{
    this->models = models;
    emit httpDataChanged(this->models);
    emit propertyChanged();
}

void HttpPostCommand::setTriggerOnNext(bool triggerOnNext)
{
    this->triggerOnNext = triggerOnNext;
    emit triggerOnNextChanged(this->triggerOnNext);
    emit propertyChanged();
}

void HttpPostCommand::readProperties(boost::property_tree::wptree& pt)
{
    AbstractCommand::readProperties(pt);

    setUrl(QString::fromStdWString(pt.get(L"url", Http::DEFAULT_URL.toStdWString())));
    setTriggerOnNext(pt.get(L"triggeronnext", Http::DEFAULT_TRIGGER_ON_NEXT));

    this->models.clear();
    if (pt.count(L"httpdata") > 0)
    {
        for (const boost::property_tree::wptree::value_type &value : pt.get_child(L"httpdata"))
        {
            this->models.push_back(KeyValueModel(QString::fromStdWString(value.second.get(L"key", L"")),
                                                 QString::fromStdWString(value.second.get(L"value", L""))));
        }
    }
}

void HttpPostCommand::writeProperties(QXmlStreamWriter& writer)
{
    AbstractCommand::writeProperties(writer);

    writer.writeTextElement("url", getUrl());
    writer.writeTextElement("triggeronnext", (getTriggerOnNext() == true) ? "true" : "false");

    if (this->models.count() > 0)
    {
        writer.writeStartElement("httpdata");
        foreach (KeyValueModel model, this->models)
        {
            writer.writeStartElement("componentdata");
            writer.writeTextElement("key", model.getKey());
            writer.writeTextElement("value", model.getValue());
            writer.writeEndElement();
        }
        writer.writeEndElement();
    }
}
